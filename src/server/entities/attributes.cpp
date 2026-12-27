// SPDX-License-Identifier: GPL-3.0-or-later
// Attributes, the game's side of them. What an entity's attributes are is entity::Attributes'
// (ents_.attrs: AttributeMap); what follows from one that changes is here, and every write goes
// through here for it (change_attribute / attribute_changed):
//
//   * who is told - the tracker, by a flag on the entity (flag::kAttrSync), at its next update;
//   * what its tick reads - an entity whose gravity, step, friction... are its own is moved by
//     them (Mover::own_physics), and one that rested is woken: a tick that is passed by must be
//     one that changes nothing;
//   * what rests on it - LivingEntity.onAttributeUpdated, which vanilla runs at the end of the
//     entity's own tick (refreshDirtyAttributes), not where the attribute changed: a mob whose
//     health is more than it may have now loses the rest when it next ticks.
//
// And the writers vanilla has by itself, read from the 26.3 jar: every living entity asks for
// its movement_speed in its first tick (LivingEntity.aiStep: removeFrost), which makes the
// instance; ServerPlayer.updatePlayerAttributes keeps the reach of a creative player and what a
// crouching one transmits; LivingEntity.setSprinting; Mob.finalizeSpawn.
//
// Not here, and refused where it is asked for (attribute_refused): a scale other than 1 - an
// entity is moved, pushed and hit at the size of its type. Not written by anything here: a
// zombie's or a horse's own draws in finalizeSpawn. (What a stack gives its holder is written
// here - equipment_changed - and what an effect gives in server/entities/effects.cpp: effect_modifiers.)
#include <algorithm>
#include <bit>
#include <utility>

#include "base/log.hpp"
#include "entity/variants.hpp"
#include "item/combat.hpp"
#include "item/tool.hpp"
#include "proto/identifier.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/jockeys.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace gp = proto::gen::physics;
namespace mobs = proto::gen::mobs;

namespace {

// What a tick of physics reads (phys::AttributeValues).
constexpr u64 kPhysics = (1ull << attr::kGravity) | (1ull << attr::kStepHeight) | (1ull << attr::kFrictionModifier) |
                         (1ull << attr::kAirDragModifier) | (1ull << attr::kBounciness) |
                         (1ull << attr::kWaterMovementEfficiency) | (1ull << attr::kMovementEfficiency) |
                         (1ull << attr::kBurningTime) | (1ull << attr::kJumpStrength) | (1ull << attr::kFlyingSpeed);

// Identifier.parse of a tag's string, as Identifier.toString writes it; false: none.
bool identifier_of(nbt::Tag tag, std::string& out) {
    if (tag.type != nbt::kString) return false;
    const std::string text = nbt::to_utf8(tag.str());
    proto::Identifier parts;
    if (!proto::parse_identifier(text, parts)) return false;
    out.assign(parts.ns);
    out += ':';
    out += parts.path;
    return true;
}

}  // namespace

float Game::type_health(u32 type) {
    const u8 supplier = attr::kSupplierOf[type];
    return supplier == attr::kNoSupplier ? 0.0f : static_cast<float>(attr::kBase[supplier][attr::kMaxHealth]);
}

// LivingEntity.getMaxHealth: "(float) getAttributeValue(MAX_HEALTH)".
float Game::max_health(u32 row) const { return static_cast<float>(ents_.attrs.value(ents_.slot[row], attr::kMaxHealth)); }

phys::AttributeValues Game::physics_values(u32 slot) const {
    const entity::Attributes& a = ents_.attrs;
    return {a.value(slot, attr::kGravity), a.value(slot, attr::kStepHeight), a.value(slot, attr::kFrictionModifier),
            a.value(slot, attr::kAirDragModifier), a.value(slot, attr::kBounciness),
            a.value(slot, attr::kWaterMovementEfficiency), a.value(slot, attr::kMovementEfficiency),
            a.value(slot, attr::kBurningTime), a.value(slot, attr::kJumpStrength),
            // (what flies has one, and nothing else: as phys::default_attributes has it, none is nought)
            a.has(slot, attr::kFlyingSpeed) ? a.value(slot, attr::kFlyingSpeed) : 0.0};
}

// An attribute of the entity in `row` was written (or its instance made): what follows.
void Game::attribute_changed(u32 row, u32 a) {
    const u32 slot = ents_.slot[row];
    if (ents_.attrs.to_sync(slot)) ents_.flags[row] |= entity::flag::kAttrSync;
    const bool range = a == attr::kWaypointTransmitRange || a == attr::kWaypointReceiveRange;
    if (UNLIKELY(range)) Locator::range_written(*this, row, a);
    const u8 update = a == attr::kMaxHealth       ? Mover::kMostHealth
                      : a == attr::kMaxAbsorption ? Mover::kMostAbsorption
                      : range                     ? Mover::kRanges
                                                  : Mover::kOther;
    if (row < players_.size()) {
        // What ServerPlayer.updatePlayerAttributes keeps - every tick, in vanilla - is looked at
        // again. (What its body travels by is read where it does, player_kind; its health is held to
        // what it may have with its next tick: tick_player_health.)
        if (a == attr::kBlockInteractionRange || a == attr::kEntityInteractionRange || a == attr::kWaypointTransmitRange)
            dirty_[row] |= kAttrDirty;
        if (update != Mover::kOther && slot < movers_.size()) movers_[slot].attr_update |= update;
        return;
    }
    const bool physics = (kPhysics >> a) & 1;
    // (FOLLOW_RANGE and TEMPT_RANGE: Mob.onAttributeUpdated - what its navigation may look at: mind_attributes.)
    if (!physics && !range && a != attr::kMaxHealth && a != attr::kMaxAbsorption && a != attr::kFollowRange &&
        a != attr::kTemptRange)
        return;
    if (slot < movers_.size() && (movers_[slot].kind == gp::kMoverLiving || movers_[slot].kind == gp::kMoverArmorStand ||
                                  movers_[slot].kind == gp::kMoverDragon)) {
        Mover& mv = movers_[slot];
        if (physics)
            mv.own_physics = !(physics_values(slot) == phys::default_attributes(ents_.type[row]));
        else
            mv.attr_update |= update;
        wake(slot);
    } else if (!physics) {
        if (slot < movers_.size()) movers_[slot].attr_update |= update;
        attr_pending_.push_back(ents_.handle(row));  // nothing ticks it: looked at when the entities tick
    }
}

// Several at once - a tag, a file: AttributeMap.apply left every instance it made dirty.
void Game::attributes_loaded(u32 row) {
    for (u64 touched = ents_.attrs.touched(ents_.slot[row]); touched; touched &= touched - 1)
        attribute_changed(row, static_cast<u32>(std::countr_zero(touched)));
}

// LivingEntity.setHealth: "Mth.clamp(health, 0, getMaxHealth())". (What takes health off an
// entity goes through Game::hurt, which ends here: server/entities/damage.cpp.)
void Game::set_health(u32 row, float health) {
    const bool waited = row < players_.size() || !vitals_of(row).at_rest() || dead_or_dying(row);
    ents_.set_health(row, std::clamp(health, 0.0f, max_health(row)));
    if (UNLIKELY(!waited && dead_or_dying(row))) count_vitals_apart(row);  // (its death is something to count)
}

// LivingEntity.refreshDirtyAttributes at the end of an entity's tick, of what onAttributeUpdated
// does about each attribute that changed: of MAX_HEALTH "if (getHealth() > getMaxHealth()) setHealth(max)".
// (A health that is less stays what it is: raising the most a mob may have heals nothing.) Of MAX_ABSORPTION the same,
// and only of that: what a tag gives of it (AbsorptionAmount) over the most, which is nought without the effect, stays until
// the first blow is taken off it (set_absorption). Of the ranges of a waypoint: whether it is on anybody's locator bar.
void Game::refresh_attributes(u32 row) {
    const u32 slot = ents_.slot[row];
    const u8 changed = slot < movers_.size() ? std::exchange(movers_[slot].attr_update, u8{0}) : u8{0};
    mind_attributes(row);
    if (changed & Mover::kMostHealth)
        if (const float most = max_health(row); health(row) > most) set_health(row, most);
    if (changed & Mover::kMostAbsorption)
        if (const float most = static_cast<float>(ents_.attrs.value(slot, attr::kMaxAbsorption)); ents_.absorption(row) > most)
            ents_.set_absorption(row, most);
    if (UNLIKELY(changed & Mover::kRanges)) Locator::changed(*this, row);
}

// What lives and has no tick here: its first tick's look at its speed, and the refresh above,
// when the entities tick - so a game that stands still leaves them be, as it does the others.
void Game::refresh_pending_attributes() {
    if (LIKELY(attr_pending_.empty())) return;
    std::vector<entity::Handle> now;
    now.swap(attr_pending_);
    for (const entity::Handle h : now) {
        const u32 row = ents_.resolve(h);
        if (row == kNone) continue;
        change_attribute(row, attr::kMovementSpeed,
                         [](entity::Attributes& at, u32 slot) { at.touch(slot, attr::kMovementSpeed); });
        refresh_attributes(row);
    }
}

// Mob.finalizeSpawn: the bonus on how far a mob follows, and which hand it uses. (Run for
// a mob that is made without a tag - /summon without one, a spawn egg - and not for one that is
// loaded: SummonCommand.createEntity, EntityType.create.)
// `group`: what the mobs that spawn together share (SpawnGroupData) - null for one that is made alone; `reason`:
// why it is made (EntitySpawnReason), where a class asks.
void Game::finalize_spawn(u32 slot, SpawnGroup* group, SpawnReason reason) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone || !entity_type::kInfo[ents_.type[row]].mob) return;
    SpawnGroup alone;  // "groupData == null": the first of its group, or the only one
    if (!group) group = &alone;
    if (const auto fn = hooks_of(ents_.type[row]).finalize; UNLIKELY(fn != nullptr)) return fn(*this, slot, *group, reason);
    finalize_shared(slot, *group, reason);
}

// ...what is not behind a hook of its class (mobs/class_hooks.hpp): Mob's, and what of a class is by its bit.
void Game::finalize_shared(u32 slot, SpawnGroup& group, SpawnReason reason) {
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    // CaveSpider.finalizeSpawn: "return groupData" - nothing of Spider's, nor of Mob's.
    if (const u8 mob = mobs::kMobOf[ents_.type[row]]; mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassCaveSpider))
        return;
    // Shulker.finalizeSpawn: "setYRot(0.0f); yHeadRot = getYRot(); setOldPosAndRot()" - before Mob's.
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) ents_.yaw[row] = 0.0f, ents_.head_yaw[row] = 0.0f;
    if (UNLIKELY(entity::is_camel(ents_.type[row]))) camel_finalized(row);  // Camel.finalizeSpawn (a camel husk's too)
    if (UNLIKELY(jockeys::carries_zombie(ents_.type[row], reason))) {
        carry_zombie(slot);  // ZombieHorse.finalizeSpawn, ahead of AbstractHorse's (server/mobs/jockeys.cpp)
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    // (The finalizeSpawn of its class - a variant, a sheep's colour, the young of a herd - before Mob's.)
    if (UNLIKELY(entity::villager_data_of(ents_.type[row]) != entity::kNoData)) finalize_villager_kind(row);
    if (UNLIKELY(entity::is_horse(ents_.type[row]))) finalize_horse(row, group);  // (server/mobs/mob_horse.cpp)
    finalize_animal(row, group);
    if ((row = ents_.by_slot(slot)) == kNone) return;  // (a strider's makes another, and rows move)
    finalize_raider(row, reason);  // (...and Raider's and PatrollingMonster's: whether it leads - server/mobs/raids.cpp)
    change_attribute(row, attr::kFollowRange, [](entity::Attributes& at, u32 s) { at.give_spawn_bonus(s); });
    // "setLeftHanded(random.nextFloat() < 0.05f)": either way, for one that somebody has become, or that a tag described, may be
    // so already.
    const bool left = random_float() < 0.05f;
    if (const entity::Cold* const c = ents_.cold(row); left != (c && (c->bits & entity::cold::kLeftHanded))) {
        ents_.make_cold(row).bits ^= entity::cold::kLeftHanded;
        ents_.dirty[row] |= 1u << gen::entity_data::mob::kMobFlags;
    }
    // (...and of a monster's, behind Mob's: a zombie's young and its attributes, a skeleton's bow, a spider's effect.)
    if (const u32 now = ents_.by_slot(slot); now != kNone) finalize_monster(now, group, reason);
}

// LivingEntity.setSprinting: the flag, and "speed.removeModifier(SPRINTING_MODIFIER_ID); if
// (sprinting) speed.addTransientModifier(SPEED_MODIFIER_SPRINTING)" - also when it sprinted, or
// did not, already: the instance is dirty every time, and the player's client is told.
void Game::set_sprinting(u32 pi, bool on) {
    ents_.set_shared_flag(pi, entity::shared_flag::kSprinting, on);
    change_attribute(pi, attr::kMovementSpeed, [on](entity::Attributes& at, u32 slot) {
        at.remove_modifier(slot, attr::kMovementSpeed, attr::kSprinting.id);
        if (on) at.add_modifier(slot, attr::kMovementSpeed, entity::fixed_modifier(attr::kSprinting), false);
    });
}

// LivingEntity.removeFrost and tryAddFrost: what is freezing is slowed by how frozen it is - a
// modifier of its speed that is taken off and, while there is frost on it and a block under it,
// put on anew with every tick.
void Game::frost_speed(u32 row) {
    static constexpr std::string_view kId = "minecraft:powder_snow";  // LivingEntity.SPEED_MODIFIER_POWDER_SNOW_ID
    const u32 slot = ents_.slot[row];
    const i32 frozen = ents_.frozen(row);
    const bool has = ents_.attrs.has_modifier(slot, attr::kMovementSpeed, kId);
    bool add = false;
    if (frozen > 0) {  // "if (!getBlockStateOnLegacy().isAir())": the block it stands on - or the one a fifth of a block under it
        namespace gp = proto::gen::physics;
        const phys::Body& body = movers_[slot].body;
        const i32 y = floor_int(ents_.y[row] - static_cast<double>(0.2f));
        world::BlockState under;
        if (body.has_support) {  // Entity.getOnPos(0.2f): a fence or a wall it stands on is that block itself
            under = world_.block(body.support[0], body.support[1], body.support[2]);
            if (!(gp::kMaterials[gp::kState[under] >> gp::kMaterialShift].flags & (gp::kFence | gp::kWallOrGate)))
                under = world_.block(body.support[0], y, body.support[2]);
        } else {
            under = world_.block(floor_int(ents_.x[row]), y, floor_int(ents_.z[row]));
        }
        add = !world::is_air(under);
    }
    if (!has && !add) return;
    // getPercentFrozen: "(float) Math.min(ticksFrozen, 140) / (float) 140"; the amount "-0.05f * that"
    const float amount = -0.05f * (static_cast<float>(std::min(frozen, 140)) / 140.0f);
    change_attribute(row, attr::kMovementSpeed, [&](entity::Attributes& at, u32 s) {
        at.remove_modifier(s, attr::kMovementSpeed, kId);
        if (add)
            at.add_modifier(s, attr::kMovementSpeed, entity::make_modifier(kId, static_cast<double>(amount), attr::kAddValue),
                            false);
    });
}

// LivingEntity.collectEquipmentChanges, of what it does to attributes: where what an entity holds
// or wears in a slot is not what it was (`before`: LivingEntity.lastEquipmentItems, or nothing at
// all for one that has just come), the modifiers the old stack gave go and the new one's come -
// transient ones, which no file keeps. ItemStack.forEachModifier: the stack's ATTRIBUTE_MODIFIERS
// first (a sword's attack damage and speed, a chestplate's armor - the item's own, item/combat.hpp),
// then its enchantments' ATTRIBUTES effects (efficiency on the hand that mines, aqua affinity on
// the head...).
// `set`: by setItemSlot - not a stack that wore, broke or was used up where it is, which nobody is told of (onEquipItem).
void Game::equipment_changed(u32 row, const ItemStack* before, const ItemStack* now, bool set) {
    static const ItemStack kNothing;
    // AbstractSkeleton.onEquipItem, of whichever slot: "reassessWeaponGoal()" - its bow goal, or its melee goal, by what
    // it holds now; one that runs is stopped.
    if (set && row >= players_.size()) reassess_weapon(row);
    if (const auto fn = hooks_of(ents_.type[row]).equipped; UNLIKELY(fn != nullptr)) fn(*this, row, before, now);
    // stopLocationBasedEffects(previous, slot, attributes): of every slot that changed, first.
    std::vector<item::Given> gone, come;
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
        const ItemStack& was = before ? before[slot] : kNothing;
        if (was.empty() || item::matches(was, now[slot])) continue;
        item::item_modifiers(was, slot, gone);
        Enchants::modifiers(*this, was, slot, gone);
    }
    // ...then the new stacks': "instance.removeModifier(modifier.id()); instance.addTransientModifier(modifier)".
    for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
        const ItemStack& is = now[slot];
        if (is.empty() || item::matches(before ? before[slot] : kNothing, is) || item::broken(is)) continue;
        item::item_modifiers(is, slot, come);
        Enchants::modifiers(*this, is, slot, come);
    }
    if (!gone.empty() || !come.empty()) change_worn_modifiers(row, gone, come);
    // ...and of either what its boots do where it goes: EnchantmentHelper.stopLocationBasedEffects, runLocationChangedEffects.
    if (Enchants::walks(*this)) return Enchants::worn_changed(*this, row, before, now);
    const ItemStack& boots = now[item::equip::kFeet];
    boots_changed(row, boots, !item::matches(before ? before[item::equip::kFeet] : kNothing, boots));
}

// What the stacks that were worn gave goes, and what those give that are worn now comes: an attribute at a time (each is a map of
// its own), in the order they were told. How many modifiers a stack has its maker says, and that may be anybody in creative mode:
// one entity has no more of them than kMaxModifierBytes, as by a command, and what goes over that gives nothing.
void Game::change_worn_modifiers(u32 row, const std::vector<item::Given>& gone, const std::vector<item::Given>& come) {
    const u32 slot = ents_.slot[row];
    entity::Attributes& at = ents_.attrs;
    const auto asked = [&](const std::vector<item::Given>& all) {
        u64 which = 0;
        for (const item::Given& g : all)
            if (at.has(slot, g.attribute)) which |= 1ull << g.attribute;  // (getInstance: none of an attribute it has not)
        return which;
    };
    std::vector<std::string_view> ids;
    for (u64 left = asked(gone); left; left &= left - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(left));
        ids.clear();
        for (const item::Given& g : gone)
            if (g.attribute == a) ids.push_back(g.id);
        at.change_modifiers(slot, a, ids, {});
        attribute_changed(row, a);
    }
    // (Weighed when all that goes is gone, whatever attribute it was of.)
    std::vector<entity::Modifier> now;
    u32 weight = come.empty() ? 0 : at.weight(slot);
    bool over = false;
    for (u64 left = asked(come); left; left &= left - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(left));
        now.clear();
        for (const item::Given& g : come) {
            if (g.attribute != a) continue;
            const u32 one = static_cast<u32>(g.id.size()) + 24;
            if (weight + one > kMaxModifierBytes) {
                over = true;
                break;
            }
            weight += one;
            now.push_back(entity::make_modifier(g.id, g.amount, g.operation));
        }
        if (!now.empty()) at.change_modifiers(slot, a, {}, now);
        attribute_changed(row, a);
    }
    if (UNLIKELY(over) && row < players_.size() && !players_[row].heavy_modifiers) {  // (said once)
        players_[row].heavy_modifiers = true;
        LOG_WARN("%s holds or wears a stack with more attribute modifiers than this server gives anybody: not all of them count",
                 players_[row].name.c_str());
    }
}

// ServerPlayer.updatePlayerAttributes: a creative player reaches further, a crouching one is
// not transmitted to anybody's locator bar. Vanilla runs it every tick of every player; here it
// runs when one of the things it asks about changed - the mode, the pose, or one of the three
// attributes themselves (somebody may have taken its modifier off: it is put back).
void Game::update_player_attributes(u32 pi) {
    const auto keep = [&](const attr::Modifier& m, bool on) {
        change_attribute(pi, m.attribute, [&](entity::Attributes& at, u32 slot) {
            if (!at.has(slot, m.attribute)) return;
            if (on)
                at.add_or_update_transient(slot, m.attribute, m);
            else
                at.remove_modifier(slot, m.attribute, m.id);
        });
    };
    const bool creative = players_[pi].mode == GameType::kCreative;
    keep(attr::kCreativeBlockRange, creative);
    keep(attr::kCreativeEntityRange, creative);
    keep(attr::kWaypointCrouch, ents_.pose[pi] == pose::kCrouching);
    dirty_[pi] &= static_cast<u8>(~kAttrDirty);  // (what the three writes above set again)
}

// What this server cannot make of an attribute: `value` is what it would be worth.
bool Game::attribute_refused(u32 a, double value, bool player, std::string& why) {
    if (a == attr::kScale && entity::sanitize(a, value) != 1.0) {
        why = "Entities of another size";
        return true;
    }
    (void)player;
    return false;
}

// ---------------------------------------------------------------------------- as a tag

// AttributeInstance.Packed.LIST_CODEC as a vanilla server reads it (tools/vanilla/command_probe.py,
// section attribute: DataFixerUpper keeps what of a list it could read). An element that is no
// compound, or names no attribute, is passed over; a base that is missing or no number is 0; of
// `modifiers` the ones that are whole are taken - an id, a number, an operation by its name.
void Game::read_attributes_tag(nbt::Tag list, std::vector<TagAttribute>& out) {
    if (!list.collection()) return;
    std::string id;
    for (const nbt::Tag e : list.elements()) {
        if (e.type != nbt::kCompound || !identifier_of(e.get("id"), id)) continue;
        const u32 a = entity::find_attribute(id);
        if (a == attr::kCount) continue;
        TagAttribute read{static_cast<u8>(a), 0.0, {}};
        if (const nbt::Tag base = e.get("base"); base.numeric()) read.base = base.as_double();
        if (const nbt::Tag modifiers = e.get("modifiers"); modifiers.collection()) {
            for (const nbt::Tag m : modifiers.elements()) {
                if (m.type != nbt::kCompound || !identifier_of(m.get("id"), id)) continue;
                const nbt::Tag amount = m.get("amount"), operation = m.get("operation");
                if (!amount.numeric() || operation.type != nbt::kString) continue;
                const u32 op = entity::find_operation(nbt::to_utf8(operation.str()));
                if (op == attr::kOperations) continue;
                read.modifiers.push_back(entity::make_modifier(id, amount.as_double(), op));
            }
        }
        out.push_back(std::move(read));
    }
}

// AttributeMap.pack: every instance that exists, with its base and its permanent modifiers -
// entries in the order the codec puts them (id, base, modifiers; id, amount, operation). The
// instances in the order of their ids: vanilla's is that of a map of objects, another every run.
void Game::write_attributes_tag(u32 row, nbt::Writer& w) const {
    const u32 slot = ents_.slot[row];
    const entity::Attributes& at = ents_.attrs;
    const u64 touched = at.touched(slot);
    w.begin_list("attributes", touched ? nbt::kCompound : nbt::kEnd, static_cast<u32>(std::popcount(touched)));
    for (u64 left = touched; left; left &= left - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(left));
        w.put_string("id", attr::kInfo[a].name);
        w.put_double("base", at.base(slot, a));
        u32 kept = 0;
        at.each_modifier(slot, a, true, [&](std::string_view, double, u32) { ++kept; });
        if (kept) {
            w.begin_list("modifiers", nbt::kCompound, kept);
            at.each_modifier(slot, a, true, [&](std::string_view id, double amount, u32 op) {
                w.put_string("id", id);
                w.put_double("amount", amount);
                w.put_string("operation", attr::kOperationNames[op]);
                w.end_compound();
            });
        }
        w.end_compound();
    }
}

}  // namespace server
