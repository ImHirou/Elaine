// SPDX-License-Identifier: GPL-3.0-or-later
// Blocks that answer a click, a hit or a step with a change of themselves: the dragon's egg, the composter, the
// respawn anchor, redstone ore, the light block.
//
// From the 26.3 jar, each function names the method it follows:
//   DragonEggBlock (teleport; a FallingBlock five ticks after it is placed), BlockUtil.packDifferenceInPosition
//   ComposterBlock (useItemOn, useWithoutItem, addLayer, extractProduce, tick; getContainer, with its InputContainer,
//   OutputContainer, EmptyContainer), Compostable
//   RespawnAnchorBlock (useItemOn, useWithoutItem, charge, explode and its ExplosionDamageCalculator)
//   RedStoneOreBlock (interact, attack, stepOn, useItemOn, randomTick), LightBlock.useWithoutItem
// (What a comparator reads of the composter, the anchor and the portal frame is Game::analog_output_signal,
// server/redstone/diodes.cpp.)
//
// What is NOT here:
//   * experience of a redstone ore that is mined.
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_FOOD_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
using world::shapes::flag;
using world::shapes::with_flag;

namespace {

constexpr u32 kLevelEventComposterFill = 1500;      // LevelEvent.COMPOSTER_FILL: `data` 1 where a layer came of it
constexpr u32 kLevelEventDragonEggTeleport = 2015;  // LevelEvent.PARTICLES_DRAGON_EGG_TELEPORT: `data` is where to
constexpr i32 kDragonEggDelay = 5;                  // DragonEggBlock.getDelayAfterPlace
constexpr i32 kComposterDelay = 20;                 // ComposterBlock: full, it is ready a second later

}  // namespace

// DragonEggBlock.teleport: a thousand tries at a place within sixteen blocks (eight up or down) that is air over
// something - and the egg is there, its trail shown to who is near.
void Game::teleport_dragon_egg(BlockState state, BlockPos pos) {
    for (u32 i = 0; i < 1000; ++i) {
        const i32 dx = static_cast<i32>(random_int(16)) - static_cast<i32>(random_int(16));
        const i32 dy = static_cast<i32>(random_int(8)) - static_cast<i32>(random_int(8));
        const i32 dz = static_cast<i32>(random_int(16)) - static_cast<i32>(random_int(16));
        const BlockPos to{pos.x + dx, pos.y + dy, pos.z + dz};
        if (to.y < world_.min_y() || to.y > world_.max_y() || !in_border(to)) continue;  // isInsideBuildHeight, isWithinBounds
        if (!world::is_air(state_for_client(to)) || world::is_air(state_for_client({to.x, to.y - 1, to.z}))) continue;
        // BlockUtil.packDifferenceInPosition(pos, to, 16, 8, 16)
        level_event(kLevelEventDragonEggTeleport, pos, ((dx + 16) & 255) << 16 | ((dy + 8) & 255) << 8 | ((dz + 16) & 255));
        set_block(to, state, kUpdateClients);
        remove_block(pos);
        return;
    }
}

// BlockBehaviour.attack: a player begins to break the block (ServerPlayerGameMode.handleBlockBreakAction).
void Game::attack_block(u32 pi, BlockState state, BlockPos pos) {
    switch (world::block_info_of(state).kind) {
        case block_kind::kDragonEgg: teleport_dragon_egg(state, pos); break;
        case block_kind::kRedstoneOre: light_redstone_ore(state, pos); break;
        case block_kind::kNoteBlock:  // NoteBlock.attack: "playNote(player, state, level, pos)" - counted, heard or not
            play_note(state, pos, pi);
            award_stat(pi, stat::gen::kPlayNoteblock);
            break;
        default: break;
    }
}

// RedStoneOreBlock.interact: it is lit. (Its dust is the client's.)
void Game::light_redstone_ore(BlockState state, BlockPos pos) {
    const BlockInfo& info = world::block_info_of(state);
    if (info.kind == block_kind::kRedstoneOre && !flag(state, info, props::redstone_ore::kLitStride))
        set_block(pos, with_flag(state, info, props::redstone_ore::kLitStride, true));
}

// "compostable.layers().get(lootContext, 0)": of an item's own one layer, by its chance - always into an empty one.
i32 Game::compost_layers(const ItemStack& stack, BlockState state, BlockPos pos) {
    if (item::Resolvable layers; item::said_compostable(stack, layers))
        return Tables::resolved(*this, layers, pos, state, i32{0});
    const u32 chance = gen::food::kCompostChance[stack.item()];
    return state == world::block_info_of(state).first_state || chance >= 100 || random_int(100) < chance ? 1 : 0;
}

// ComposterBlock.addLayer: so many layers more. Full, it is ready a second later. Returns the state it is in then.
BlockState Game::compost(BlockState state, BlockPos pos, i32 layers, u32 by) {
    if (layers <= 0) return state;
    const BlockInfo& info = world::block_info_of(state);
    // "Math.clamp(fillLevel + layersToAdd, 0, 7)" (as Java adds: the most there is empties one that is not empty)
    const i32 level = std::clamp(java_add(static_cast<i32>(state - info.first_state), layers), 0, 7);
    const BlockState filled = static_cast<BlockState>(info.first_state + level);
    set_block(pos, filled);
    game_event(events::kBlockChange, pos, by, filled);
    if (level == 7) schedule_tick(pos, state, kComposterDelay);
    return filled;
}

// ComposterBlock.extractProduce, of a ready one: bone meal out of its top, and it is empty. Returns the state it is in then.
// (`by`: a player, or a farmer. Rows move.)
BlockState Game::take_compost(BlockState state, BlockPos pos, u32 by) {
    const BlockState empty = static_cast<BlockState>(world::block_info_of(state).first_state);
    const u32 slot = ents_.slot[by];
    const double x = pos.x + 0.5 + static_cast<double>((random_float() - 0.5f) * 0.7f);
    const double z = pos.z + 0.5 + static_cast<double>((random_float() - 0.5f) * 0.7f);
    spawn_item(ItemStack(gen::item::kBoneMeal, 1), x, pos.y + 1.01, z, 10);
    empty_composter(state, pos, ents_.by_slot(slot));
    play_sound(gen::sound::kBlockComposterEmpty, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    return empty;
}

// ComposterBlock.empty
BlockState Game::empty_composter(BlockState state, BlockPos pos, u32 by) {
    const BlockState empty = static_cast<BlockState>(world::block_info_of(state).first_state);
    set_block(pos, empty);
    game_event(events::kBlockChange, pos, by, empty);
    return empty;
}

// ComposterBlock.getContainer: a composter is a container (WorldlyContainerHolder), made of its state each time somebody asks,
// and good for one change. One that has room (InputContainer) has a place under its top, a ready one (OutputContainer) one over
// its bottom, and one that is full and not ready yet none at all (EmptyContainer) - which is a container still: a dropper that
// points at it keeps what it has, and a hopper under it looks for nothing that lies about.
bool Game::composter_open(const ContainerView& c, u32 face) {
    return face == world::kUp && !c.spent && c.composter - world::block_info_of(c.composter).first_state < 7;
}
// ...InputContainer.canPlaceItemThroughFace, setChanged: one of `stack`, if that is compost. It is gone whether a layer comes of
// it or not.
void Game::composter_takes(ContainerView& c, ItemStack& stack, u32 face) {
    if (stack.empty() || !composter_open(c, face) || !item::compostable(stack)) return;
    c.spent = true;
    const BlockPos pos = c.pos[0];
    const BlockState now = compost(c.composter, pos, compost_layers(stack, c.composter, pos), kNone);
    level_event(kLevelEventComposterFill, pos, now != c.composter ? 1 : 0);
    stack.shrink(1);
    if (stack.empty()) stack = {};
}
// ...OutputContainer, asked from below: the bone meal of a ready one. It is empty as that is taken out, before anybody knows
// whether there is a place for it (SimpleContainer.removeItem: "setChanged()"): a hopper that has none has lost it, in vanilla
// too. (And setChanged() comes a second time, behind it: the change is told twice.)
bool Game::composter_gives(const ContainerView& c, ItemStack& out) {
    if (c.composter - world::block_info_of(c.composter).first_state != 8) return false;
    empty_composter(c.composter, c.pos[0], kNone);
    game_event(events::kBlockChange, c.pos[0], kNone, world::block_info_of(c.composter).first_state);
    out = ItemStack(gen::item::kBoneMeal, 1);
    return true;
}

// RespawnAnchorBlock.findStandUpPosition: a place about it - its own height first, then a step down, a step up -, or on it; one
// that does not hurt, if there is one.
bool Game::stand_beside_anchor(BlockPos pos, double out[3]) const {
    static constexpr i32 kAround[8][2] = {{0, -1}, {-1, 0}, {0, 1}, {1, 0}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (const bool careful : {true, false}) {
        for (const i32 up : {0, -1, 1})
            for (const auto& by : kAround)
                if (safe_dismount_location({pos.x + by[0], pos.y + up, pos.z + by[1]}, careful, gen::entity_type::kPlayer, out))
                    return true;
        if (safe_dismount_location({pos.x, pos.y + 1, pos.z}, careful, gen::entity_type::kPlayer, out)) return true;
    }
    return false;
}

// RespawnAnchorBlock.charge: one more, of an anchor that holds fewer than four; heard by everybody. (`by`: kNone, a dispenser.)
void Game::charge_anchor(BlockPos pos, BlockState state, u32 by) {
    const BlockState charged = static_cast<BlockState>(state + 1);
    set_block(pos, charged);
    game_event(events::kBlockChange, pos, by, charged);
    play_sound(gen::sound::kBlockRespawnAnchorCharge, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               1.0f);
}

// useItemOn and useWithoutItem of the blocks of this file.
Game::Used Game::use_clicked(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    Player& p = players_[pi];
    const BlockInfo& info = world::block_info_of(state);
    const bool main_hand = hand == cb::SwingAnimation::kMainHand;
    switch (info.kind) {
        case block_kind::kDragonEgg:  // DragonEggBlock.useWithoutItem
            if (!main_hand) return Used::kPass;
            teleport_dragon_egg(state, pos);
            return Used::kSuccess;
        case block_kind::kComposter: {
            const u32 level = state - info.first_state;
            if (level < 8 && item::compostable(held)) {
                // (A full one that is not ready takes nothing, and the click is its all the same.)
                if (level < 7) {
                    const BlockState now = compost(state, pos, compost_layers(held, state, pos), pi);
                    level_event(kLevelEventComposterFill, pos, now != state ? 1 : 0);
                    award_stat(pi, stat::used(held.item()));
                    consume(pi, hand);
                }
                return of_item(Used::kSuccess);
            }
            if (!main_hand || level != 8) return Used::kPass;
            take_compost(state, pos, pi);
            return Used::kSuccess;
        }
        case block_kind::kRespawnAnchor: {
            const u32 charges = state - info.first_state;
            const auto fuel = [](const ItemStack& s) { return !s.empty() && s.item() == gen::item::kGlowstone; };
            if (fuel(held) && charges < 4) {
                charge_anchor(pos, state, pi);
                consume(pi, hand);
                return of_item(Used::kSuccess);
            }
            // "PASS": the main hand leaves the click to an off hand that would charge it.
            if (!main_hand || (fuel(p.menu.inv.items[inv::kOffhand]) && charges < 4) || charges == 0) return Used::kPass;
            if (anchor_works(pos)) {  // useWithoutItem: a place to come back to, if it is none yet
                const Player::Respawn& now = p.respawn;
                if (now.set && now.dimension == dimension_ && now.pos == pos) return Used::kConsume;
                set_respawn_position(pi, pos, 0.0f, 0.0f, false, true);
                play_sound(gen::sound::kBlockRespawnAnchorSetSpawn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5,
                           pos.z + 0.5, 1.0f, 1.0f);
                return Used::kSuccessServer;
            }
            // Where anchors do not work: explode - the block gone first; beside water that
            // would flow, or under water, it breaks no block (its calculator gives the place water's resistance).
            remove_block(pos);
            bool in_water = world::holds_water(state_for_client({pos.x, pos.y + 1, pos.z}));
            for (u32 dir = world::kNorth; dir <= world::kEast && !in_water; ++dir) {
                const BlockPos at{pos.x + world::kStepX[dir], pos.y, pos.z + world::kStepZ[dir]};
                const world::FluidState fluid = world::fluid_of(state_for_client(at));
                // isWaterThatWouldFlow: a source; or two levels and more of it, with no water under it.
                if (!(world::fluid::kFlags[fluid] & world::fluid::kInWater)) continue;
                in_water = world::fluid_source(fluid) ||
                           (world::fluid_amount(fluid) >= 2 && !world::holds_water(state_for_client({at.x, at.y - 1, at.z})));
            }
            Blast blast = tnt_blast();
            blast.damage_type = gen::damage::kBadRespawnPoint;
            blast.spares_blocks = in_water;
            blast.from_centre = true;  // (badRespawnPointExplosion(boomPos))
            blast.fire = true;         // "level.explode(null, source, calculator, pos, 5.0F, true, BLOCK)"
            blast.interaction = Blast::kBlock;
            explode(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 5.0f, kNone, &blast);
            return Used::kSuccessServer;
        }
        case block_kind::kRedstoneOre: {
            // RedStoneOreBlock.useItemOn: it lights up - and the click goes on to a block that would be placed.
            light_redstone_ore(state, pos);
            if (using_ && !held.empty() && held.info().block != gen::kNoBlock) {
                const BlockPos next{pos.x + world::kStepX[using_->direction], pos.y + world::kStepY[using_->direction],
                                    pos.z + world::kStepZ[using_->direction]};
                // "new BlockPlaceContext(player, hand, itemStack, hitResult).canPlace()"
                if (can_be_replaced(pi, state_for_client(pos), held, *using_, true) ||
                    can_be_replaced(pi, state_for_client(next), held, *using_, false))
                    return Used::kPass;
            }
            return Used::kSuccess;
        }
        case block_kind::kLight:  // LightBlock.useWithoutItem: one level more, at the hands of who may (canUseGameMasterBlocks)
            if (!main_hand) return Used::kPass;
            if (!(p.instabuild() && p.level >= cmd::kGamemasters)) return Used::kConsume;
            set_block(pos,
                      static_cast<BlockState>(info.first_state + (state - info.first_state + props::light::kLevelStride) %
                                                                     (16 * props::light::kLevelStride)),
                      kUpdateClients);
            return Used::kSuccessServer;
        default: return Used::kPass;
    }
}

// BlockBehaviour.tick of them.
void Game::tick_clicked(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kComposter:  // ComposterBlock.tick: full, it is ready
            if (state - info.first_state != 7) break;
            set_block(pos, static_cast<BlockState>(state + 1));
            play_sound(gen::sound::kBlockComposterReady, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                       1.0f);
            break;
        default: break;
    }
}

// BlockBehaviour.onPlace of them.
void Game::clicked_placed(BlockState state, const BlockInfo& info, BlockPos pos) {
    switch (info.kind) {
        case block_kind::kDragonEgg: schedule_tick(pos, state, kDragonEggDelay); break;  // FallingBlock.onPlace
        case block_kind::kComposter:  // one that is set full (a command's) is ready a second later
            if (state - info.first_state == 7) schedule_tick(pos, state, kComposterDelay);
            break;
        default: break;
    }
}

}  // namespace server
