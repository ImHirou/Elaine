// SPDX-License-Identifier: GPL-3.0-or-later
// A player breaks a block. From the 26.3 jar:
//   ServerPlayerGameMode (handleBlockBreakAction, tick, incrementDestroyProgress, abortDestroyBlock,
//   destroyAndAck, destroyBlock), ServerLevel.destroyBlockProgress, BlockBehaviour.getDestroyProgress,
//   Player.getDestroySpeed / hasCorrectToolForDrops, Block.playerWillDestroy / playerDestroy,
//   TntBlock.playerWillDestroy
//
// Who breaks blocks at once (a creative player) says so and the block is gone. Everybody else
// mines: the client says where it began, counts by itself - a tick's share of the block every
// tick, the same sum as below - and says when it thinks it is done; the server counts ticks
// between the two and takes the client's word if 0.7 of the block is done by its own reckoning.
// What the others see of it are the cracks (block_destruction: a stage whenever it changes) and
// a level event a tick; what the miner is told is the ack of its predictions, and the block
// again wherever the server does not agree.
//
// The state is vanilla's field for field (Game::Player::Mining), its oddities with it: a block
// that was let go of too early is "delayed" and counted on with the tick it began at where the
// ticks spent on it are meant, so it goes a tick later - and the stage the others are shown then
// is a tick count's low byte.
#include <cmath>

#include "item/codec.hpp"
#include "item/tool.hpp"
#include "server/blocks/mining.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/piglins.hpp"
#include "server/records/criteria.hpp"
#include "server/redstone/redstone.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
using item::ItemStack;
using world::BlockState;
namespace block_kind = gen::block_kind;
namespace props = gen::props;

namespace {

// ServerLevel.destroyBlockProgress: the cracks are shown to who is within 32 blocks.
constexpr double kCracksRange = 1024.0;
constexpr u32 kLevelEventDestroyProgress = 2019;       // LevelEvent.PARTICLES_DESTROY_PROGRESS
constexpr u32 kLevelEventDestroyProgressSound = 2020;  // LevelEvent.PARTICLES_AND_SOUND_DESTROY_PROGRESS
constexpr float kDoneEnough = 0.7f;                    // what the server must have counted when a client says "done"

// A float as Java makes an int of it (f2i): toward zero, the ends of the range for what is beyond
// them, nothing for what is no number.
i32 f2i(float v) {
    if (std::isnan(v)) return 0;
    if (v >= 2147483648.0f) return INT32_MAX;
    if (v <= -2147483648.0f) return INT32_MIN;
    return static_cast<i32>(v);
}

}  // namespace

// Player.hasCorrectToolForDrops
bool Game::has_correct_tool(u32 pi, BlockState state) const {
    const u32 block = world::block_of(state);
    return !item::requires_tool(block) || item::correct_for_drops(players_[pi].menu.inv.selected_item(), block);
}

// BlockState.getDestroyProgress(player, level, pos): the share of the block this player takes off it in a tick.
float Game::destroy_progress(u32 pi, BlockState state) {
    Player& p = players_[pi];
    // (What a stack says of blocks is gone through before the first of them, which its holder pays for: until then it takes
    // nothing off any. Everything else that asks a tool comes behind this one.)
    if (const u64 cost = item::tool_to_make(p.menu.inv.selected_item()); UNLIKELY(cost != 0) && !admit_copy(p, cost)) return 0.0f;
    const u32 block = world::block_of(state);
    const u32 slot = ents_.slot[pi];
    mining::Miner m;
    m.mining_efficiency = ents_.attrs.value(slot, entity::attr::kMiningEfficiency);
    m.block_break_speed = ents_.attrs.value(slot, entity::attr::kBlockBreakSpeed);
    m.eyes_in_water = p.eyes_in_water;
    if (m.eyes_in_water) {
        // "getAttribute(SUBMERGED_MINING_SPEED).getValue()": the one of them that is asked for as
        // an instance, which is there from then on - told to its client, kept in its file.
        if (!((ents_.attrs.touched(slot) >> entity::attr::kSubmergedMiningSpeed) & 1))
            change_attribute(pi, entity::attr::kSubmergedMiningSpeed,
                             [](entity::Attributes& at, u32 s) { at.touch(s, entity::attr::kSubmergedMiningSpeed); });
        m.submerged_mining_speed = ents_.attrs.value(slot, entity::attr::kSubmergedMiningSpeed);
    }
    // What its client said when it last moved. (A vanilla server moves a player by itself as
    // well, every tick, and asks that: docs/architecture.md, "Mining".)
    m.on_ground = (ents_.flags[pi] & entity::flag::kOnGround) != 0;
    if (UNLIKELY(ents_.effects.any(slot))) {
        namespace fx = gen::effect;
        m.dig_speed = std::max(ents_.effects.amplifier(slot, fx::kHaste), ents_.effects.amplifier(slot, fx::kConduitPower));
        m.fatigue = ents_.effects.amplifier(slot, fx::kMiningFatigue);
    }
    return mining::destroy_progress(item::destroy_time(block),
                                    mining::destroy_speed(item::mining_speed(p.menu.inv.selected_item(), block), m),
                                    has_correct_tool(pi, state));
}

// ServerLevel.destroyBlockProgress: to everybody near but the miner, whose client draws its own. `row`: who breaks it, a
// player or a mob at a door (goals_doors.cpp).
void Game::destroy_block_progress(u32 row, BlockPos pos, i32 progress) {
    if (UNLIKELY(!may_be_loud())) return;
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::BlockDestruction{ents_.net_id(row), pos.x, pos.y, pos.z, progress});
    const u32 n = static_cast<u32>(players_.size());
    for (u32 i = 0; i < n; ++i) {
        const double dx = pos.x - ents_.x[i], dy = pos.y - ents_.y[i], dz = pos.z - ents_.z[i];
        if (i != row && dx * dx + dy * dy + dz * dz < kCracksRange) out(i).append(scratch_.data, scratch_.len);
    }
}

// ServerPlayerGameMode.handleBlockBreakAction. (The ack is the caller's: it follows whatever happened here.)
void Game::handle_block_break_action(u32 pi, const sb::PlayerAction& a) {
    using A = sb::PlayerAction;
    Player& p = players_[pi];
    Player::Mining& m = p.mining;
    const BlockPos pos = a.pos;
    if (!within_reach(pi, pos)) {  // "too far": nothing is said, and the ack takes the client's prediction back
        if (m.destroying && a.action == A::kAbortDestroyBlock) abort_destroy_block(pi, pos);
        return;
    }
    if (pos.y > world_.max_y()) {  // "too high"
        send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
        return;
    }
    if (a.action == A::kStartDestroyBlock) {
        if (UNLIKELY(!may_interact(pos))) {  // "may not interact" (Level.mayInteract)
            send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
            return;
        }
        if (p.instabuild()) return destroy_and_ack(pi, pos);  // "creative destroy"
        if (action_restricted(pi, pos)) {                     // told what is there
            send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
            return;
        }
        m.start = m.ticks;
        float progress = 1.0f;
        const BlockState state = state_for_client(pos);
        if (!world::is_air(state)) {
            // EnchantmentHelper.onHitBlock(level, player.getMainHandItem(), player, player, MAINHAND, Vec3.atCenterOf(pos),
            // blockState, ...): of the jar's there is channeling's, which asks for a trident that flies. BlockState.attack: the
            // dragon egg's, the redstone ore's and the note block's (server/blocks/clicked.cpp).
            if (beside(gen::combat::kDoesHitBlock)) {
                const double middle[3] = {pos.x + 0.5, pos.y + 0.5, pos.z + 0.5};
                Enchants::hit_block(*this, p.menu.inv.selected_item(), item::equip::kMainhand, pi, pi, middle, state);
            }
            attack_block(pi, state, pos);
            progress = destroy_progress(pi, state);
        }
        if (!world::is_air(state) && progress >= 1.0f) return destroy_and_ack(pi, pos);  // "insta mine"
        // "abort destroying since another started (client insta mine, server disagreed)"
        if (m.destroying) send(pi, cb::BlockUpdate{m.pos.x, m.pos.y, m.pos.z, state_for_client(m.pos)});
        m.destroying = true;
        m.pos = pos;
        m.direction = a.direction;
        const i32 stage = f2i(progress * 10.0f);
        destroy_block_progress(pi, pos, stage);
        m.last_stage = stage;
    } else if (a.action == A::kChangeDestroyDirection) {
        m.direction = a.direction;
    } else if (a.action == A::kStopDestroyBlock) {
        if (pos == m.pos) {
            const i32 spent = static_cast<i32>(m.ticks - m.start);
            const BlockState state = state_for_client(pos);
            if (!world::is_air(state)) {
                const float progress = destroy_progress(pi, state) * static_cast<float>(spent + 1);
                if (progress >= kDoneEnough) {
                    m.destroying = false;
                    destroy_block_progress(pi, pos, cb::BlockDestruction::kNone);
                    return destroy_and_ack(pi, pos);  // "destroyed"
                }
                if (!m.delayed) {
                    m.destroying = false;
                    m.delayed = true;
                    m.delayed_pos = pos;
                    m.delayed_start = m.start;
                }
            }
        }
        // "stopped destroying": nothing is said.
    } else if (a.action == A::kAbortDestroyBlock) {
        abort_destroy_block(pi, pos);
    }
}

// ServerPlayerGameMode.abortDestroyBlock. (lastSentState stays what it was, as there.)
void Game::abort_destroy_block(u32 pi, BlockPos pos) {
    Player::Mining& m = players_[pi].mining;
    m.destroying = false;
    if (!(m.pos == pos)) destroy_block_progress(pi, m.pos, cb::BlockDestruction::kNone);  // "Mismatch in destroy block pos"
    destroy_block_progress(pi, pos, cb::BlockDestruction::kNone);
}

// ServerPlayerGameMode.incrementDestroyProgress
float Game::increment_destroy_progress(u32 pi, BlockState state, BlockPos pos, i32 ticks) {
    Player::Mining& m = players_[pi].mining;
    const float progress = destroy_progress(pi, state) * static_cast<float>(java_add(ticks, 1));
    const i32 stage = f2i(progress * 10.0f);
    if (stage != m.last_stage) {
        destroy_block_progress(pi, pos, stage);
        m.last_stage = stage;
    }
    return progress;
}

// ServerPlayerGameMode.tick, of every player: a player is no frozen entity, so in a game that
// stands too. It is the first thing of ServerPlayer.tick, ahead of its menu.
void Game::tick_mining() {
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        Player::Mining& m = players_[pi].mining;
        ++m.ticks;
        if (LIKELY(!(ents_.flags[pi] & entity::flag::kGone))) tick_warnings(players_[pi].warnings);  // (behind gameMode.tick)
        if (LIKELY(!m.delayed && !m.destroying)) continue;
        if (UNLIKELY(ents_.flags[pi] & entity::flag::kGone))
            continue;  // (dead and out of the level: ServerPlayer.tick runs no more)
        if (m.delayed) {
            const BlockPos pos = m.delayed_pos;
            const BlockState state = state_for_client(pos);
            if (world::is_air(state)) {
                m.delayed = false;
            } else if (increment_destroy_progress(pi, state, pos, m.delayed_start) >= 1.0f) {  // (the tick it began at: sic)
                m.delayed = false;
                destroy_block(pi, pos);
            }
        } else {
            const BlockState state = state_for_client(m.pos);
            if (world::is_air(state)) {
                destroy_block_progress(pi, m.pos, cb::BlockDestruction::kNone);
                m.last_stage = -1;
                m.destroying = false;
            } else {
                const i32 spent = static_cast<i32>(m.ticks - m.start);
                increment_destroy_progress(pi, state, m.pos, spent);
                // The dust of it, and every fourth tick its sound: to the miner too.
                level_event(spent % 4 == 0 ? kLevelEventDestroyProgressSound : kLevelEventDestroyProgress, m.pos, m.direction);
            }
        }
    }
}

// ServerPlayerGameMode.destroyAndAck: where the block stays, the client is told what is there -
// it took the block away on its side already.
void Game::destroy_and_ack(u32 pi, BlockPos pos) {
    if (!destroy_block(pi, pos)) send(pi, cb::BlockUpdate{pos.x, pos.y, pos.z, state_for_client(pos)});
}

// ServerPlayerGameMode.destroyBlock
bool Game::destroy_block(u32 pi, BlockPos pos) {
    const BlockState state = state_for_client(pos);
    {
        const Player& p = players_[pi];
        // DebugStickItem.canDestroyBlock: "this.handleInteraction(player, state, level, pos, false, itemStack); return false"
        if (const ItemStack& held = p.menu.inv.selected_item();
            UNLIKELY(!held.empty() && held.info().kind == gen::item_kind::kDebugStick)) {
            use_debug_stick(pi, 0, pos, false);
            return false;
        }
        if (!item::can_destroy_block(p.menu.inv.selected_item(), p.instabuild())) return false;
        // GameMasterBlock: Player.canUseGameMasterBlocks, or it stays.
        if ((world::block_info_of(state).flags & world::block_flag::kGameMaster) &&
            !(p.instabuild() && p.level >= cmd::kGamemasters))
            return false;
        if (action_restricted(pi, pos)) return false;
    }
    // ("BlockEntity blockEntity = this.level.getBlockEntity(pos)": what a block drops may be its block entity's to say.)
    if (UNLIKELY(world::flags_of(state) & world::state::kBlockEntity)) block_entity_at(pos);
    const BlockState adjusted = player_will_destroy(pi, pos, state);
    const bool creative = players_[pi].instabuild();                         // Player.preventsBlockDrops
    const ItemStack destroyed_with = players_[pi].menu.inv.selected_item();  // as it is before it wears
    const bool can_destroy = !creative && has_correct_tool(pi, adjusted);
    // Block.getDrops, for playerDestroy below: asked here, while the block entity is there to be
    // asked for its name (vanilla keeps the block entity in hand past the block's removal).
    // (A plant of two blocks has dropped already: DoublePlantBlock.playerWillDestroy - and its
    // playerDestroy is Block's for air, which costs the breath of it and drops nothing.)
    const bool dropped = double_plant(world::block_info_of(adjusted).kind);
    mined_.clear();
    if (can_destroy && !dropped) block_drops(adjusted, pos, destroyed_with, true, mined_, 0, nullptr, pi, true);
    // (BeehiveBlock.playerDestroy lets the bees of the block entity it was handed out: taken here, before it is gone.)
    hive_leaving_ = {};
    if (can_destroy && world::block_info_of(adjusted).kind == block_kind::kBeehive)
        if (const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z); ref && !(ref->data & kOpaqueBlockEntity))
            if (Hive* h = hive_of(ref->data)) {
                hive_leaving_ = *h;
                h->bees.clear();
            }
    // Level.removeBlock: what stays is the block of the fluid the state held (air for a dry one).
    const bool changed = remove_block(pos);
    // Block.destroy - MovingPistonBlock's alone: the base behind a block that was on its way goes with it.
    if (changed && world::block_info_of(adjusted).kind == block_kind::kMovingPiston) {
        const u32 facing = redstone::moving_facing(adjusted);
        const BlockPos behind{pos.x - world::kStepX[facing], pos.y - world::kStepY[facing], pos.z - world::kStepZ[facing]};
        const BlockState base = world_.block(behind.x, behind.y, behind.z);
        if (const world::BlockInfo& info = world::block_info_of(base);
            info.kind == block_kind::kPiston && redstone::piston_extended(base, info))
            remove_block(behind);
    }
    if (creative) return true;
    mine_block(pi, adjusted);
    if (changed && can_destroy) {
        award_stat(pi,
                   stat::mined(world::block_of(adjusted)));  // Block.playerDestroy: "Stats.BLOCK_MINED.get(this)", of a plant too
        player_destroy(pi, pos, dropped ? world::kAir : adjusted, destroyed_with);
    }
    mined_.clear();
    return true;
}

// Block.playerWillDestroy, and the classes that have their own.
BlockState Game::player_will_destroy(u32 pi, BlockPos pos, BlockState state) {
    // TntBlock: an unstable one goes off in the hands of who is not creative.
    if (world::block_info_of(state).kind == block_kind::kTnt && !players_[pi].instabuild() &&
        (state - props::tnt::kFirst) / props::tnt::kUnstableStride == 0)
        prime_tnt(pos, 80, true);
    // DoorBlock, DoublePlantBlock: who gets no drop takes the lower half with the upper one, without
    // one (a door: "preventsBlockDrops() || !hasCorrectToolForDrops", and no door asks for a tool) -
    // and a plant drops here for anybody else, while both its halves stand (Block.dropResources).
    if (const u32 kind = world::block_info_of(state).kind; two_halves(kind) || double_plant(kind)) {
        if (players_[pi].instabuild()) {
            prevent_drop_from_bottom_part(pi, pos, state);
        } else if (kind != block_kind::kDoor) {
            mined_.clear();
            block_drops(state, pos, players_[pi].menu.inv.selected_item(), true, mined_, 0, nullptr, pi);
            for (ItemStack& stack : mined_) pop_resource(pos, std::move(stack));
            mined_.clear();
            spawn_after_break(state, pos, players_[pi].menu.inv.selected_item(), pi);
        }
    }
    if (world::block_info_of(state).kind == block_kind::kCreakingHeart)
        heart_will_be_destroyed(pi, pos, state);  // server/blocks/creaking_hearts.cpp
    // Block.spawnDestroyParticles: the others see and hear it break (its own client did that by
    // itself). Of air too, as vanilla sends it.
    if (world::block_info_of(state).kind == block_kind::kBed) bed_will_be_destroyed(pi, pos, state);
    if (world::block_info_of(state).kind == block_kind::kShulkerBox) shulker_will_be_destroyed(pi, pos, state);
    if (const u32 kind = world::block_info_of(state).kind;
        chest_kind(kind) && !bare_container(kind) && kind != block_kind::kShulkerBox)
        loot_will_spill(pi, pos);
    if (world::block_info_of(state).kind == block_kind::kBeehive)
        hive_will_be_destroyed(pi, pos, state);  // server/blocks/hives.cpp
    if (world::block_info_of(state).kind == block_kind::kDecoratedPot) state = pot_will_be_destroyed(pi, pos, state);
    // PistonHeadBlock.playerWillDestroy: who gets no drop takes the base with the head, without one.
    if (world::block_info_of(state).kind == block_kind::kPistonHead && players_[pi].instabuild()) {
        const u32 facing = redstone::head_facing(state);
        const BlockPos behind{pos.x - world::kStepX[facing], pos.y - world::kStepY[facing], pos.z - world::kStepZ[facing]};
        if (world::shapes::fits_head(state, world_.block(behind.x, behind.y, behind.z))) break_block(behind, false);
    }
    // TripWireBlock.playerWillDestroy: shears in the hand disarm it before it goes (a change of 260: nobody is told) -
    // so that its hooks are let go, not set off.
    if (world::block_info_of(state).kind == block_kind::kTripwire &&
        players_[pi].menu.inv.selected_item().item() == gen::item::kShears &&
        (state - props::tripwire::kFirst) / props::tripwire::kDisarmedStride % 2 != 0) {  // (disarmed: true, false)
        set_block(pos, static_cast<BlockState>(state - props::tripwire::kDisarmedStride), kUpdateAged);
        game_event(events::kShear, pos, pi);
    }
    // "if (state.is(BlockTags.GUARDED_BY_PIGLINS)) PiglinAi.angerNearbyPiglins(serverLevel, player, false)": whether they see it
    // or not
    if (UNLIKELY(piglins::guarded(world::block_of(state)))) piglins::anger_nearby(*this, pi, false);
    game_event(events::kBlockDestroy, pos, pi, state);  // (Block's, of every class)
    // BaseFireBlock.playerWillDestroy: a fire that is put out is heard to go out, by its player too
    // ("levelEvent(null, 1009, pos, 0)") - and is not seen to break (its spawnDestroyByEntityParticles is empty).
    if (const u32 kind = world::block_info_of(state).kind; kind == block_kind::kFire || kind == block_kind::kSoulFire) {
        level_event(kLevelEventExtinguishFire, pos, 0);
        return state;
    }
    // (Block.spawnDestroyParticles(level, player, pos, state): this event whatever the class - a
    // StrawBedBlock's own is the one of a block that breaks by itself, Game::break_block.)
    level_event(kLevelEventDestroyBlock, pos, static_cast<i32>(state), pi);
    return state;
}

// ItemStack.mineBlock: the tool wears - Item.mineBlock's or ShearsItem's rule of when, by the
// TOOL's damage_per_block - and what has one is counted as used, whether it wore or not.
void Game::mine_block(u32 pi, BlockState state) {
    const ItemStack& tool = players_[pi].menu.inv.selected_item();
    const u32 used = item::has_tool(tool) ? tool.item() : 0;
    if (const i32 wear = item::mining_wear(tool, world::block_of(state))) hurt_and_break(pi, cb::SwingAnimation::kMainHand, wear);
    if (used) award_stat(pi, stat::used(used));
}

// A spectator mines nothing, and an adventurer what the CAN_BREAK of the stack in his main hand names.
bool Game::action_restricted(u32 pi, BlockPos pos) {
    const Player& p = players_[pi];
    if (LIKELY(p.may_build())) return false;
    return p.spectator() || !Tables::names_block(*this, p.menu.inv.selected_item(), item::component::kCanBreak, pos, pi);
}

// "abilities.mayBuild || itemStack.canPlaceOnBlockInAdventureMode(the block at pos.relative(direction.getOpposite()))"
bool Game::may_use_at(u32 pi, BlockPos at, u32 face, const ItemStack& held) {
    if (LIKELY(players_[pi].may_build())) return true;
    const BlockPos on{at.x - world::kStepX[face], at.y - world::kStepY[face], at.z - world::kStepZ[face]};
    return Tables::names_block(*this, held, item::component::kCanPlaceOn, on, pi);
}

// ItemStack.hurtAndBreak(amount, owner, hand), of what a player holds.
void Game::hurt_and_break(u32 pi, u32 hand, i32 amount) {
    wear(pi, hand == cb::SwingAnimation::kMainHand ? item::equip::kMainhand : item::equip::kOffhand, amount);
}

// LivingEntity.getItemBySlot: what an entity holds or wears in an EquipmentSlot - a player's
// inventory, anything else's cold row; nothing, for what has none.
const ItemStack& Game::equipment(u32 row, u32 slot) const {
    static const ItemStack kNothing;
    if (row < players_.size()) {
        const Inventory& inv = players_[row].menu.inv;
        static constexpr u8 kSlots[item::equip::kCount] = {0,           inv::kOffhand, inv::kFeet, inv::kLegs,
                                                           inv::kChest, inv::kHead,    inv::kBody, inv::kSaddle};
        return slot == item::equip::kMainhand ? inv.selected_item() : inv.items[kSlots[slot]];
    }
    const entity::Cold* cold = ents_.cold(row);
    return cold ? cold->worn[slot] : kNothing;
}

// ItemStack.hurtAndBreak(amount, owner, slot): the stack an entity has in an EquipmentSlot is
// `amount` nearer to its end - less what its enchantments let it off - and at its end it is gone.
void Game::wear(u32 row, u32 slot, i32 amount) {
    const bool player = row < players_.size();
    if (equipment(row, slot).empty()) return;
    ItemStack& stack = const_cast<ItemStack&>(equipment(row, slot));  // (the game's own, which nothing else holds)
    // processDurabilityChange: what does not wear, and whose things do not (hasInfiniteMaterials).
    if (!stack.damageable() || (player && players_[row].instabuild())) return;
    if (amount > 0) amount = Enchants::wear(*this, stack, amount, row);
    if (amount == 0) return;
    // applyDamage(getDamageValue() + amount): setDamageValue clamps to 0 .. MAX_DAMAGE - which a stack's own may be any -;
    // isBroken at the end of it. (An advancement hears of the number as it is.)
    const i32 now = java_add(item::damage_value(stack), amount), most = item::max_damage(stack);
    if (player) Criteria::item_durability_changed(*this, row, stack, now);
    wear_to(row, slot, std::clamp(now, 0, most));
}

// LivingEntity.onEquippedItemBroken, and ServerPlayer's: everyone who sees the entity is told, and a player itself - the crack,
// and the pieces flying, an event a slot (entityEventForEquipmentBreak) -, and a player's is counted.
void Game::item_broke(u32 row, u32 slot, u32 item) {
    static constexpr u8 kBroke[item::equip::kCount] = {47, 48, 52, 51, 50, 49, 65, 68};
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::EntityEvent{ents_.net_id(row), kBroke[slot]});
    tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
    if (row >= players_.size()) return;
    out(row).append(scratch_.data, scratch_.len);
    award_stat(row, stat::broken(item));
}

// ItemStack.applyDamage, of the same stack: it is as worn as `now` says, and at its end it is gone.
void Game::wear_to(u32 row, u32 slot, i32 now) {
    const bool player = row < players_.size();
    ItemStack& stack = const_cast<ItemStack&>(equipment(row, slot));  // (as above)
    if (stack.empty()) return;
    if (now >= item::max_damage(stack)) {
        // The stack is one less (of one: nothing).
        const u32 broken = stack.item();
        stack.shrink(1);
        item_broke(row, slot, broken);
        // LivingEntity.detectEquipmentUpdates comes with its wearer's next tick: a player's own
        // (tick_players), a mob's the game's (show_worn).
        if (player)
            touch_inventory(row);
        else
            worn_pending_.push_back(ents_.handle(row));
    } else {
        set_damage(row, slot, now);
    }
}

// ItemStack.hurtAndBreak(amount, level, null, onBreak): a stack that nobody holds - a dispenser's - is `amount`
// nearer to its end, less what its enchantments let it off, and gone at it.
void Game::wear_stack(ItemStack& stack, i32 amount, u32 whose) {
    if (stack.empty() || !stack.damageable()) return;
    if (amount > 0) amount = Enchants::wear(*this, stack, amount, whose);
    if (amount == 0) return;
    const i32 most = item::max_damage(stack);
    const i32 now = std::clamp(java_add(item::damage_value(stack), amount), 0, most);
    if (now >= most) {
        stack.shrink(1);
        if (stack.empty()) stack = {};
        return;
    }
    u8 bytes[8];  // (put_varint stores eight bytes, whatever the number's length)
    item::PatchBuilder patch(stack.patch());
    patch.set(item::component::kDamage, {bytes, static_cast<usize>(put_varint(bytes, static_cast<u32>(now)) - bytes)});
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), stack.count(), id);
}

// ItemStack.setDamageValue of the stack an entity has in an EquipmentSlot: "Mth.clamp(value, 0, getMaxDamage())".
void Game::set_damage(u32 row, u32 slot, i32 value) {
    if (equipment(row, slot).empty()) return;
    ItemStack& stack = const_cast<ItemStack&>(equipment(row, slot));  // (the game's own, which nothing else holds)
    u8 bytes[8];  // (put_varint stores eight bytes, whatever the number's length)
    item::PatchBuilder patch(stack.patch());
    const u32 now = static_cast<u32>(std::clamp(value, 0, item::max_damage(stack)));
    patch.set(item::component::kDamage, {bytes, static_cast<usize>(put_varint(bytes, now) - bytes)});
    item::PatchId id = 0;
    // (PatchedDataComponentMap.set: what is mended whole has no damage of its own any more, and is as good as new.)
    if (patch.build(id) == item::Verdict::kOk) stack = ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), id));
    // LivingEntity.detectEquipmentUpdates comes with its wearer's next tick: a player's own
    // (tick_players), a mob's the game's (show_worn).
    if (row < players_.size())
        touch_inventory(row);
    else
        worn_pending_.push_back(ents_.handle(row));
}

// LivingEntity.detectEquipmentUpdates, of what is nobody's inventory and has had something happen
// to what it wears since its last tick: what the stacks give its attributes now, and who sees it
// is shown them. (None of it was set by setItemSlot - a helmet the sun wears does not begin the drawing of a skeleton's
// bow anew -, or it was by equip_in_world, which has looked at its goals already.)
void Game::show_worn() {
    for (usize i = 0; i < worn_pending_.size(); ++i) {
        const u32 row = ents_.resolve(worn_pending_[i]);
        if (row == kNone || !ents_.cold(row)) continue;
        entity::Cold& c = ents_.make_cold(row);
        const ItemStack* const shown = tracker_.shown_equipment(row);
        const ItemStack* now = c.worn;
        ItemStack told[item::equip::kCount];
        // equipmentHasChanged, of a class that has another answer to it: what it calls the same stays what it was.
        if (const auto other = hooks_of(ents_.type[row]).other_equipment; UNLIKELY(other != nullptr)) {
            for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
                const ItemStack was = shown ? shown[slot] : ItemStack();
                told[slot] = other(was, c.worn[slot]) ? c.worn[slot] : was;
            }
            now = told;
        }
        equipment_changed(row, shown, now, false);
        tracker_.show_equipment(row, now, out_.data());
    }
    worn_pending_.clear();
    boots_left_.clear();  // (each of them was among these, or is no more)
}

// Block.playerDestroy: the block drops what its table gave this tool (mined_: Block.dropResources,
// then its spawnAfterBreak; the statistic is counted by destroy_block, which knows whose), which costs the player a little
// (FoodConstants.EXHAUSTION_MINE) - and the classes that have their own.
void Game::player_destroy(u32 pi, BlockPos pos, BlockState state, const ItemStack& tool) {
    cause_exhaustion(pi, food::kExhaustionMine);
    for (ItemStack& stack : mined_) pop_resource(pos, std::move(stack));
    mined_.clear();
    spawn_after_break(state, pos, tool, pi);
    // IceBlock: water where the ice was, if what is under it is something to lie on or a liquid -
    // unless the tool keeps ice whole. (Where water evaporates there is none: not in this dimension.)
    if (item::mining_hook_of(world::block_of(state)) == item::mining_hook::kIce && !item::prevents_ice_melting(tool) &&
        item::ice_melts_over(world::block_of(state_for_client({pos.x, pos.y - 1, pos.z}))))
        set_block(pos, static_cast<BlockState>(gen::block::kWater));
    // BeehiveBlock: Block's, then its bees out (server/blocks/hives.cpp).
    if (world::block_info_of(state).kind == block_kind::kBeehive) hive_destroyed(pi, pos, state, tool);
    // TurtleEggBlock: the block is gone, and what it held less one egg is there again (decreaseEggs).
    if (item::mining_hook_of(world::block_of(state)) == item::mining_hook::kTurtleEgg) decrease_eggs(state, pos);
}

}  // namespace server
