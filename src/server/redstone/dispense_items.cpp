// SPDX-License-Identifier: GPL-3.0-or-later
// What a dispenser does with an item that is used on the block before it, or on whoever stands there. Ports of (26.3), each a
// DispenseItemBehavior; the whole list of them, and where each is, is docs/conventions/redstone.md's ("What a dispenser does"):
//   DispenseItemBehavior.bootStrap   a full bucket (poured out; with somebody in it: server/items/mob_buckets.cpp), bone meal,
//                                    glowstone (a respawn anchor charged), a brush (an armadillo's scute), honeycomb (wax)
//   ShearsDispenseItemBehavior       a hive, or whoever can be shorn (server/mobs/shearing.cpp)
//   SpawnEggItemBehavior             whom the egg names, before it
//   SulfurCubeBlockDispenseItemBehavior   a block that a cube before it swallows - TNT as well, before it is lit
//
// Each uses what a hand's use of the item is made of: nothing is ported twice. What they are heard by - 1000, or the click -,
// what leaves the dispenser and what stays in it is Game::dispense_from's (server/redstone/dispensers.cpp), by what is returned
// here.
#include "base/among.hpp"
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/mobs/sulfur_cube.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace it = proto::gen::item;

namespace {

constexpr u32 kEventGrowth = 1505, kEventWaxOn = 3003;  // LevelEvent.PARTICLES_AND_SOUND_PLANT_GROWTH, _WAX_ON

}  // namespace

// `stack`: what lies in the slot that was drawn (the caller's copy: what is done here may move the dispenser's own) - one less
// of it, or worn, where that is what comes of it. `remainder`: what is left of the one that was used up, which the caller puts in
// its place; `stack` is as it was then.
Game::Dispensed Game::dispense_use(BlockPos pos, u32 facing, ItemStack& stack, ItemStack& remainder) {
    const BlockPos front{pos.x + world::kStepX[facing], pos.y + world::kStepY[facing], pos.z + world::kStepZ[facing]};
    const u32 item = stack.item();
    const auto used_up = [&] {
        stack.shrink(1);
        if (stack.empty()) stack = {};
        return Dispensed::kDone;
    };
    switch (item) {
        case it::kWaterBucket:
        case it::kLavaBucket:
        case it::kPowderSnowBucket: {
            // "bucket.emptyContents(null, level, target, null)": into what gives way or takes it, and else the bucket is thrown
            // out as it is - by a behaviour of its own ("defaultDispenseItemBehavior.dispense").
            const bool empties =
                item == it::kPowderSnowBucket
                    ? empty_snow_bucket(front)
                    : empty_bucket(kNone, item == it::kWaterBucket ? world::fluid::kWater : world::fluid::kLava, front, nullptr);
            if (!empties) return Dispensed::kDroppedTwice;
            remainder = ItemStack(it::kBucket, 1);
            return Dispensed::kDone;
        }
        case it::kBoneMeal:
            // "growCrop(dispensed, level, target) || growWaterPlant(dispensed, level, target, null)"
            if (!grow_crop(front) && !grow_water_plant(front, world::kDown)) return Dispensed::kFailed;
            level_event(kEventGrowth, front, 15);
            return used_up();
        case it::kGlowstone: {
            const BlockState there = world_.block(front.x, front.y, front.z);
            const world::BlockInfo& info = world::block_info_of(there);
            if (info.kind != block_kind::kRespawnAnchor) return Dispensed::kDropped;
            if (there - info.first_state >= 4) return Dispensed::kFailed;  // (RespawnAnchorBlock.CHARGE is 4: full)
            charge_anchor(front, there, kNone);
            return used_up();
        }
        case it::kHoneycomb: {
            BlockState waxed;  // (no game event of it, and of a double chest this half alone: HoneycombItem.useOn's are a hand's)
            if (!wax_block(front, waxed)) return Dispensed::kDropped;
            level_event(kEventWaxOn, front, 0);
            play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, front.x + 0.5, front.y + 0.5, front.z + 0.5,
                       1.0f, 1.0f);
            return used_up();
        }
        case it::kShears:
            if (!shear_hive(front, stack) && !shear_somebody(front, stack)) return Dispensed::kFailed;
            wear_stack(stack, 1);
            return Dispensed::kDone;
        case it::kBrush:
            // Vanilla's behaviour of a brush says "setSuccess(false)" where there is nobody to brush, and never says true again:
            // from the first time on that one fails, every brush in every dispenser clicks, whatever it does. (Until the server
            // is started again. There that is of all dimensions together; a game here knows of its own alone.)
            if (!brush_armadillo(front, stack)) {
                brush_failed_ = true;
                return Dispensed::kFailed;
            }
            wear_stack(stack, 16);
            return brush_failed_ ? Dispensed::kFailed : Dispensed::kDone;
        case it::kTnt:
            // "if (!getGameRules().get(TNT_EXPLODES)) { setSuccess(false); return dispensed; }", then a cube that swallows it
            // ("dispenseBlock(level, target, dispensed)": and no word of a success), then it is lit: "setSuccess(true)". So
            // behind one that was refused what a cube swallows clicks, too, until one has been lit again. (As with a brush.)
            if (UNLIKELY(!tnt_explodes_)) {
                tnt_refused_ = true;
                return Dispensed::kFailed;
            }
            if (!SulfurCubeCode::feed(*this, front, stack)) {
                tnt_refused_ = false;
                return Dispensed::kNotMine;
            }
            used_up();
            return tnt_refused_ ? Dispensed::kFailed : Dispensed::kDone;
        default: break;
    }
    if (stack.info().kind == gen::item_kind::kMobBucket) {  // (the same behaviour as a bucket of water's: "checkExtraContent")
        const Dispensed how = dispense_mob_bucket(front, stack);
        if (how == Dispensed::kDone) remainder = ItemStack(it::kBucket, 1);
        return how;
    }
    // DispenserBlock.getDefaultDispenseMethod, of what is in no registry of behaviours: what is worn, then what a cube swallows,
    // then an egg that says whose it is.
    if (base::among(gen::dispenser::kSpecial, item) || stack.equip_slot() != gen::kNoEquipSlot) return Dispensed::kNotMine;
    if (base::among(gen::kSulfurCubeSwallowable, item))
        return SulfurCubeCode::feed(*this, front, stack) ? used_up() : Dispensed::kNotMine;
    if (stack.info().kind == gen::item_kind::kSpawnEgg &&
        item::effective(stack, item::component::kEntityData).state == item::Patches::State::kSet) {
        // "type.spawn(level, dispensed, null, source.pos().relative(direction), DISPENSER, direction != UP, false)". Where that
        // makes nothing - a monster in peace - the egg stays, and nothing says so: it is no OptionalDispenseItemBehavior.
        const EggType egg = egg_type(stack);
        if (egg.ok && !dispenser_may_use(stack)) return Dispensed::kFailed;
        if (!egg.ok || !can_spawn(egg.type) || hatch(kNone, stack, egg, front, facing != world::kUp, false) == kNone)
            return Dispensed::kDone;
        game_event(events::kEntityPlace, pos);  // (at the dispenser)
        return used_up();
    }
    return Dispensed::kNotMine;
}

}  // namespace server
