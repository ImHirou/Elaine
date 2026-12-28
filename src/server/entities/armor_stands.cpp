// SPDX-License-Identifier: GPL-3.0-or-later
// Armor stands, put up and handled. From the 26.3 jar: ArmorStandItem.useOn, ArmorStand (interact, getClickedSlot, isDisabled,
// swapItem), and the behaviour of one in a dispenser (DispenseItemBehavior.bootStrap).
//
// What a stand is once it is there - what hurts it, what it drops, its wobble - is server/entities/damage.cpp's
// (Game::hurt_armor_stand), what it wears its Cold's, as a mob's is (Game::equip_in_world), and what its tag says of it
// server/save/entity_tags.cpp's: a small one, or a marker, is not made here, and nothing below asks about them.
#include <cmath>

#include "ai/mind.hpp"
#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;

// ArmorStandItem.useOn: on the block that was clicked - or against it, or in the place of what gives way (BlockPlaceContext) -
// where there is room for it, and nobody and nothing is. It looks to whoever put it up, by eighths of a turn.
Game::Used Game::place_armor_stand(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    if (u.direction == world::kDown) return Used::kFail;
    BlockPos at = u.pos;
    if (!can_be_replaced(pi, world_.block(at.x, at.y, at.z), held, u, true))  // (three layers of snow do not give way)
        at = {at.x + world::kStepX[u.direction], at.y + world::kStepY[u.direction], at.z + world::kStepZ[u.direction]};
    const entity_type::Info& info = entity_type::kInfo[entity_type::kArmorStand];
    const world::Aabb box = world::entity_box(static_cast<double>(at.x) + 0.5, static_cast<double>(at.y),
                                              static_cast<double>(at.z) + 0.5, info.width, info.height);
    // "if (level.noCollision(null, box) && level.getEntities(null, box).isEmpty())"
    if (!no_collision(box, kNone)) return Used::kFail;
    entities_in(box, item_scratch_);
    if (!item_scratch_.empty()) return Used::kFail;
    // createDefaultStackConfig: its name and data, and the ENTITY_DATA of a stack that has an armor stand's
    EggType stand = egg_type(held);
    const bool told = stand.ok && stand.type == entity_type::kArmorStand && !stand.rest.empty();
    if (!told) stand.rest = {};
    stand.ok = true, stand.type = entity_type::kArmorStand;
    if (!may_use(pi, held)) return Used::kFail;  // (what the stack says of it is kept with it)
    const u32 slot = hatch(pi, held, stand, at, true, true);
    if (slot == kNone) return Used::kFail;
    const u32 row = ents_.by_slot(slot);
    // "(float)Mth.floor((Mth.wrapDegrees(context.getRotation() - 180.0f) + 22.5f) / 45.0f) * 45.0f"
    const float yaw = std::floor((ai::wrap_degrees(ents_.yaw[pi] - 180.0f) + 22.5f) / 45.0f) * 45.0f;
    ents_.yaw[row] = yaw, ents_.pitch[row] = 0.0f;
    // (Its head's own turn, which nobody sees: of one that was loaded the tag's, else what LivingEntity's constructor draws:
    // "setYRot(random.nextFloat() * 360.0f)".)
    if (!told) ents_.head_yaw[row] = random_float() * 360.0f;
    tracker_.created_as_it_is(row);
    play_sound(gen::sound::kEntityArmorStandPlace, cb::Sound::kSourceBlocks, ents_.x[row], ents_.y[row], ents_.z[row], 0.75f,
               0.8f);
    game_event_of(events::kEntityPlace, row, pi);
    consume(pi, u.hand);
    return Used::kSuccess;
}

// The dispenser's: "EntityTypes.ARMOR_STAND.spawn(level, config, pos, EntitySpawnReason.DISPENSER, false, false)" - on the floor
// of the block before it, whatever is there, turned as the dispenser is - "armorStand.setYRot(direction.toYRot())", and then what
// the stack's own data says, which is merged over that. False: none was made, and the stack stays as it is.
bool Game::dispense_armor_stand(BlockPos at, u32 facing, const ItemStack& stack) {
    EggType stand = egg_type(stack);
    const bool told = stand.ok && stand.type == entity_type::kArmorStand && !stand.rest.empty();
    if (!told) stand.rest = {};
    stand.ok = true, stand.type = entity_type::kArmorStand;
    // Direction.toYRot: "(float)((this.data2d & 3) * 90)" - of up and down, which have -1, 270
    const float yaw = facing < world::kNorth ? 270.0f : static_cast<float>(hanging::quarter(facing) * 90);
    if (!dispenser_may_use(stack)) return false;
    const u32 slot = hatch(kNone, stack, stand, at, false, false, &yaw);
    if (slot == kNone) return false;
    const u32 row = ents_.by_slot(slot);
    if (!told) {
        ents_.head_yaw[row] = random_float() * 360.0f;  // (as of one put up by hand, above)
        tracker_.created_as_it_is(row);
    }
    play_sound(gen::sound::kEntityArmorStandPlace, cb::Sound::kSourceBlocks, ents_.x[row], ents_.y[row], ents_.z[row], 0.75f,
               0.8f);  // ArmorStandItem.playSound, of a dispenser's too
    return true;
}

namespace {

// EquipmentSlot.getFilterBit(0): its id - 0 the main hand, 1..4 feet to head, 5 the off hand.
constexpr u8 kFilter[eq::kCount] = {0, 5, 1, 2, 3, 4, 6, 7};
constexpr u32 kNoTaking = 8, kNoPutting = 16;  // DISABLE_TAKING_OFFSET, DISABLE_PUTTING_OFFSET

bool shut(const entity::Cold* c, u32 slot, u32 offset) {
    return c && (static_cast<u32>(c->disabled_slots) >> ((kFilter[slot] + offset) & 31) & 1) != 0;
}

}  // namespace

// ArmorStand.interact, of a hand on it `y` over its feet. An empty hand takes off what it is on (getClickedSlot); one that holds
// something puts that where it is worn - one of it, or in the place of what is there -, or into a hand, where the stand shows
// arms. A name tag names it, as anything that lives.
Game::Used Game::use_armor_stand(u32 pi, u32 row, u32 hand, double y) {
    Player& p = players_[pi];
    ItemStack& in_hand = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (!in_hand.empty() && in_hand.item() == gen::item::kNameTag) return Used::kPass;
    const entity::Cold* c = ents_.cold(row);
    const bool arms = c && (c->bits & entity::cold::kShowArms);
    // isDisabled: "(this.disabledSlots & 1 << slot.getFilterBit(0)) != 0 || slot.getType() == Type.HAND && !this.showArms()"
    const auto disabled = [&](u32 slot) { return shut(c, slot, 0) || (slot <= eq::kOffhand && !arms); };
    // LivingEntity.getEquipmentSlotForItem: where it is worn, if the stand can use that - else the hand, as of none.
    u32 its = in_hand.empty() ? u32{item::kNoEquipSlot} : u32{in_hand.equip_slot()};
    if (its == item::kNoEquipSlot || !can_use_slot(row, its)) its = eq::kMainhand;
    u32 slot = its;
    if (in_hand.empty()) {
        // getClickedSlot. (Its scale is not in it: it is one here, and it is not small.)
        const auto has = [&](u32 s) { return !equipment(row, s).empty(); };
        u32 clicked = eq::kMainhand;
        if (y >= 0.1 && y < 0.1 + 0.45 && has(eq::kFeet))
            clicked = eq::kFeet;
        else if (y >= 0.9 + 0.0 && y < 0.9 + 0.7 && has(eq::kChest))
            clicked = eq::kChest;
        else if (y >= 0.4 && y < 0.4 + 0.8 && has(eq::kLegs))
            clicked = eq::kLegs;
        else if (y >= 1.6 && has(eq::kHead))
            clicked = eq::kHead;
        else if (!has(eq::kMainhand) && has(eq::kOffhand))
            clicked = eq::kOffhand;
        slot = disabled(clicked) ? its : clicked;
        if (!has(slot)) return Used::kPass;
    } else if (disabled(its)) {
        return Used::kFail;
    }
    // swapItem
    const ItemStack worn = equipment(row, slot), held = in_hand;
    if (shut(c, slot, worn.empty() ? kNoPutting : kNoTaking)) return Used::kPass;
    if (!may_use(pi, held) || !may_use(pi, worn)) return Used::kFail;
    if (!held.empty() && worn.empty() && (p.instabuild() || held.count() > 1)) {
        equip_in_world(row, slot, held.with_count(1));
        consume(pi, hand);
    } else if (held.count() > 1) {
        return Used::kPass;  // ("if (!itemStack.isEmpty()) return false": a stack takes the place of nothing)
    } else {
        equip_in_world(row, slot, held);
        in_hand = worn;
        p.menu.inv.hand_moved += hand == 0;
        touch_inventory(pi);
    }
    return Used::kSuccessServer;
}

}  // namespace server
