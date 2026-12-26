// SPDX-License-Identifier: GPL-3.0-or-later
// Whose a mob is, and what it does for being tame (docs/conventions/taming.md), each function by the method it follows (26.3):
//   OwnableEntity (getOwner, getRootOwner), EntityReference (getEntity, readWithOldOwnerConversion),
//   TamableAnimal (tame, setTame, setOwner, setOrderedToSit, feed, isOwnedBy, considersEntityAsAlly, unableToMoveToOwner,
//   shouldTryTeleportToOwner, tryToTeleportToOwner, teleportToAroundBlockPos, maybeTeleportTo, canTeleportTo, die,
//   readAdditionalSaveData, addAdditionalSaveData), Entity.isAlliedTo, Mob.usePlayerItem, DyeColor.getMixedColor,
//   LivingEntity (setLastHurtMob, getLastHurtMob, getLastDamageSource)
// Its goals are goals_tame.cpp's. What a class below TamableAnimal says otherwise is a hook of its own (class_hooks.hpp).
//
// Whose it is, that it is tame and that it sits are the entity's (entity::Cold): shown to whoever sees it.
//
// What is NOT here:
//   * an owner that a tag names by a player's name (worlds from before 1.7.6: OldUsersConverter asks a service of Mojang's);
//   * an owner in another dimension, of whom vanilla's getOwner knows where it is: owner_of finds nobody
//     (docs/conventions/taming.md, "An owner who is elsewhere").
#include <array>
#include <cmath>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/criteria.hpp"

#include "ai/path_type.hpp"
#include "item/food.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;
namespace path = proto::gen::path;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kNone = entity::kNone;

// Mob.getPathfindingMalus of each type while its FollowOwnerGoal runs: water costs it nothing.
constexpr auto kFollowsMalus = [] {
    std::array<std::array<float, path::kTypeCount>, std::size(mobs::kMalus)> all{};
    for (usize row = 0; row < all.size(); ++row) {
        std::copy_n(mobs::kMalus[row], path::kTypeCount, all[row].begin());
        all[row][path::kWater] = 0.0f;
    }
    return all;
}();

static_assert(
    [] {
        for (u32 type = 0; type < entity_type::kCount; ++type)
            if (entity::is_tamable(type) != listed(mobs::kTamables, type)) return false;
        return true;
    }(),
    "entity::is_tamable is not the types of class TamableAnimal");

// "instanceof OwnableEntity"
constexpr bool ownable(u32 type) { return entity::is_tamable(type) || entity::is_horse(type) || type == entity_type::kVex; }

}  // namespace

// ---------------------------------------------------------------------------- tame, and told to sit

void Game::tell_to_sit(u32 row, bool on) {
    if (told_to_sit(row) != on) ents_.make_cold(row).told_to_sit = on;
}

void Game::set_tame(u32 row, bool tame, bool side_effects) {
    ents_.set_tame_flag(row, entity::tame::kTame, tame);
    if (const auto fn = hooks_of(ents_.type[row]).tamed) fn(*this, row, side_effects);
}

// "setTame(true, true); setOwner(player); if (player instanceof ServerPlayer serverPlayer) TAME_ANIMAL.trigger(serverPlayer,
// this)".
void Game::tame_by(u32 row, u32 pi) {
    const u32 slot = ents_.slot[row];
    const entity::Ref by = refer_to(pi);
    set_tame(row, true, true);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    ents_.set_owner(row, by);
    Criteria::tame_animal(*this, pi, row);
}

// What the tryToTame of each class begins with: "if (random.nextInt(one_in) == 0) { tame(player); ...; broadcastEntityEvent(this,
// 7) } else broadcastEntityEvent(this, 6)" - hearts, or smoke. What a class does besides, of one that it tamed, is behind this.
bool Game::try_to_tame(u32 row, u32 pi, u32 one_in) {
    if (random_int(one_in) != 0) {
        entity_event(row, 6);
        return false;
    }
    const u32 slot = ents_.slot[row];
    tame_by(row, pi);
    if ((row = ents_.by_slot(slot)) != kNone) entity_event(row, 7);
    return true;
}

// Mob.usePlayerItem: "itemStack.consume(1, player)", and what is left of it (USE_REMAINDER: a stew's bowl) in its place, or in
// the inventory beside what is left of the stack - of a player who is given everything neither.
void Game::use_up_food(u32 row, u32 pi, u32 hand) {
    if (const auto fn = hooks_of(ents_.type[row]).use_item; UNLIKELY(fn != nullptr) && fn(*this, row, pi, hand)) return;
    const Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const item::Edible of = item::edible_of(held);
    if (of.consumed() && of.remainder != item::kNoRemainder && !p.instabuild())
        return filled_result(pi, hand, ItemStack(of.remainder, 1));
    consume(pi, hand);
}

// playEatingSound: a class's own (a nautilus's, "makeSound(...)") - or a cat's, the one of them that has a sound of its variant
// for it: "playSound(getSoundSet().eatSound().value(), 1.0f, 1.0f)", which draws no pitch. (Animal's is nothing: a wolf is not
// heard.)
void Game::tame_eats(u32 row) {
    if (const auto fn = hooks_of(ents_.type[row]).eats) return fn(*this, row);
    if (const mobs::SoundSet* set = sound_set(row); set && set->eat != mobs::kNoSound) mob_play_sound(row, set->eat, 1.0f, 1.0f);
}

// "foodProperties = itemStack.get(FOOD); usePlayerItem(player, hand, itemStack); heal(foodProperties != null ? healingFactor *
// (float) foodProperties.nutrition() : defaultHeal); playEatingSound()"
void Game::feed_tame(u32 row, u32 pi, u32 hand, float factor, float otherwise) {
    const Player& p = players_[pi];
    u32 nutrition = 0;
    const bool food = item::food_of(hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand], nutrition);
    use_up_food(row, pi, hand);
    heal(row, food ? factor * static_cast<float>(nutrition) : otherwise);
    tame_eats(row);
}

// ---------------------------------------------------------------------------- whose it is

entity::Ref Game::owner_ref(u32 row) const {
    const u32 type = ents_.type[row];
    if (entity::is_tamable(type)) {
        const entity::Cold* c = ents_.cold(row);
        return c ? c->owner : entity::Ref{};
    }
    if (!ownable(type)) return {};
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (type == entity_type::kVex) return m ? own<VexOwn>(*m, mobs::kClassVex).owner : entity::Ref{};
    if (!m || !is_a(*m, mobs::kClassAbstractHorse)) return {};
    const HorseOwn& h = own<HorseOwn>(*m, mobs::kClassAbstractHorse);
    return {h.owner, 0, h.has_owner};
}

// OwnableEntity.getOwner: "EntityReference.getLivingEntity(getOwnerReference(), level())". One that is somebody's asks this in
// every look of its selectors: of one whose owner is here it is one lookup by a handle, which the entity keeps.
u32 Game::owner_of(u32 row) {
    u32 owner;
    if (LIKELY(entity::is_tamable(ents_.type[row]))) {
        const entity::Cold* c = ents_.cold(row);
        if (LIKELY(!c || !c->owner.some)) return kNone;
        owner = referred(ents_.make_cold(row).owner);
    } else if (ents_.type[row] == entity_type::kVex) {  // (likewise)
        ai::Mind* m = mind_of(ents_.slot[row]);
        owner = m ? referred(own<VexOwn>(*m, mobs::kClassVex).owner) : kNone;
    } else {
        entity::Ref of = owner_ref(row);
        owner = referred(of);
    }
    return owner != kNone && living(owner) ? owner : kNone;
}

// "entity == getOwner()": who has the UUID, and is in the level.
bool Game::owned_by(u32 row, u32 who) const {
    if (who == kNone) return false;
    const entity::Cold* c = ents_.cold(row);
    return c && c->owner.some && ents_.uuid[who] == c->owner.id && living(who) && in_level(who) != kNone;
}

// (Vanilla's getOwner finds a player in whichever dimension it is.) Null: whose it is is here, or is no player.
const Roster::Row* Game::owner_elsewhere(u32 row) const {
    if (others_.count() == 0) return nullptr;
    const entity::Ref owner = owner_ref(row);
    return owner.some ? others_.who(owner.id) : nullptr;
}

// Whose the one is whose it is, and so on: nobody, where that goes round. (A chain of more than thirty-two, which only tags make,
// is nobody's either: vanilla follows it to its end.)
u32 Game::root_owner(u32 row) {
    u32 seen[32] = {row}, n = 1;
    u32 owner = owner_of(row);
    while (owner != kNone && UNLIKELY(ownable(ents_.type[owner]))) {
        const u32 next = owner_of(owner);
        for (u32 i = 0; i < n; ++i)
            if (next == seen[i]) return kNone;
        if (n == std::size(seen)) return kNone;
        seen[n++] = owner;
        owner = next;
    }
    return owner;
}

// "tamableAnimal.getOwner() == other.getOwner()" (HurtByTargetGoal.alertOthers): one who is on the server is somebody, in
// whichever dimension; whoever is not is nobody, and nobody's are of one owner.
bool Game::same_owner(u32 row, u32 other) {
    const auto whose = [&](u32 of) {
        const entity::Ref owner = owner_ref(of);
        return owner.some && (owner_of(of) != kNone || others_.who(owner.id)) ? owner : entity::Ref{};
    };
    const entity::Ref one = whose(row), its = whose(other);
    return one.some == its.some && (!one.some || one.id == its.id);
}

// Entity.considersEntityAsAlly: "isAlliedTo(other.getTeam())" - and AbstractIllager's, behind it: "if (other.is(EntityTypeTags.
// ILLAGER_FRIENDS)) return getTeam() == null && other.getTeam() == null". (The friends are the types of its class: gen_mobs holds
// them to that.)
bool Game::sides_with(u32 row, u32 other) const {
    if (same_team(row, other)) return true;
    return listed(mobs::kIllagers, ents_.type[row]) && listed(mobs::kIllagers, ents_.type[other]) && team_of(row) == 0 &&
           team_of(other) == 0;
}

// ...and the classes that have one of their own: what is tame takes its owner's side and sides with whom that one sides
// (TamableAnimal), an allay is with whom it likes, an evoker with the vexes of its side (the hook `ally`).
bool Game::considers_ally(u32 row, u32 other) {
    if (is_tame(row)) {
        const u32 owner = root_owner(row);
        if (other == owner) return true;
        if (owner != kNone) {
            row = owner;
        } else if (UNLIKELY(!ents_.teams.none())) {  // (one who is in another dimension sides by its team: it is a player)
            if (const Roster::Row* away = owner_elsewhere(row)) {
                const u32 team = team_by_name(away->name);
                return team != 0 && team == team_of(other);
            }
        }
    }
    if (const auto fn = hooks_of(ents_.type[row]).ally; UNLIKELY(fn != nullptr) && fn(*this, row, other)) return true;
    return sides_with(row, other);
}

// Entity.isAlliedTo(entity)
bool Game::allied(u32 row, u32 other) {
    if (other == kNone) return false;
    return row == other || considers_ally(row, other) || considers_ally(other, row);
}

bool Game::wants_to_attack(u32 row, u32 target, u32 owner) {
    const auto fn = hooks_of(ents_.type[row]).wants_to_attack;
    return fn == nullptr || fn(*this, row, target, owner);
}

// ---------------------------------------------------------------------------- how it keeps with them

// "isOrderedToSit() || isPassenger() || mayBeLeashed() || getOwner() != null && getOwner().isSpectator()"
bool Game::kept_from_owner(u32 row) {
    // (Leashable.mayBeLeashed: somebody leads it, or a tag says that somebody does and who that is is not here yet.)
    if (told_to_sit(row) || is_passenger(row) || ents_.leads.find(ents_.slot[row])) return true;
    const u32 owner = owner_of(row);
    return owner != kNone && owner < players_.size() && players_[owner].spectator();
}

// "owner != null && distanceToSqr(getOwner()) >= 144.0"
bool Game::far_from_owner(u32 row) {
    const u32 owner = owner_of(row);
    if (owner == kNone) return false;
    const double dx = ents_.x[row] - ents_.x[owner], dy = ents_.y[row] - ents_.y[owner], dz = ents_.z[row] - ents_.z[owner];
    return dx * dx + dy * dy + dz * dz >= 144.0;
}

// tryToTeleportToOwner -> teleportToAroundBlockPos: ten tries at a block three or less off its owner's, and none less than two
// both ways - the first that it may be put on (maybeTeleportTo): it is there at once, turned as it was, and follows no path any
// more.
void Game::teleport_to_owner(MobTick& t) {
    const u32 owner = owner_of(t.row);
    if (owner == kNone) return;
    const BlockPos to{floor_int(ents_.x[owner]), floor_int(ents_.y[owner]), floor_int(ents_.z[owner])};
    for (u32 attempt = 0; attempt < 10; ++attempt) {
        const i32 xd = static_cast<i32>(random_int(7)) - 3, zd = static_cast<i32>(random_int(7)) - 3;
        if (std::abs(xd) < 2 && std::abs(zd) < 2) continue;
        const i32 yd = static_cast<i32>(random_int(3)) - 1;
        const BlockPos at{java_add(to.x, xd), java_add(to.y, yd), java_add(to.z, zd)};
        if (!can_teleport_to(t, at)) continue;
        snap_mob(t.row, static_cast<double>(at.x) + 0.5, static_cast<double>(at.y), static_cast<double>(at.z) + 0.5);
        ai::nav_stop(t.mind.nav, path_pool_);  // "navigation.stop()": its own, whoever it sits on
        // What the rest of the thought reads of where it is.
        t.self.x = ents_.x[t.row], t.self.y = ents_.y[t.row], t.self.z = ents_.z[t.row];
        t.self.who.bottom = t.self.y;
        return;
    }
}

// canTeleportTo: a cell it could walk in ("WalkNodeEvaluator.getPathTypeStatic(this, pos) == PathType.WALKABLE"), not on leaves -
// unless it flies -, and its body there, off the middle of the block as it is now, in nobody's way.
bool Game::can_teleport_to(const MobTick& t, BlockPos pos) const {
    if (ai::cell_type(world_, pos.x, pos.y, pos.z) != path::kWalkable) return false;
    const auto flies = hooks_of(t.mind.type).flies_to_owner;
    if (!(flies != nullptr && flies(*this, t.row)) &&
        world::block_info_of(world_.block(pos.x, java_sub(pos.y, 1), pos.z)).kind == block_kind::kLeaves)
        return false;
    world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    const double by[3] = {static_cast<double>(java_sub(pos.x, floor_int(t.self.x))),
                          static_cast<double>(java_sub(pos.y, floor_int(t.self.y))),
                          static_cast<double>(java_sub(pos.z, floor_int(t.self.z)))};
    for (u32 a = 0; a < 3; ++a) box.min[a] += by[a], box.max[a] += by[a];
    return no_collision(box, t.slot, t.self.who);
}

const float* Game::malus_of(u32 row, const ai::Mind* mind) const {
    const u32 of = mobs::kMalusRow[ents_.type[row]];
    return mind && UNLIKELY(own<TamableOwn>(*mind, mobs::kClassTamableAnimal).water_free) ? kFollowsMalus[of].data()
                                                                                          : mobs::kMalus[of];
}

// ---------------------------------------------------------------------------- its young

// What the getBreedOffspring of a wolf, a cat, a nautilus says of the young one: "if (isTame()) { baby.setOwnerReference(
// getOwnerReference()); baby.setTame(true, true); }" - `row`: whose turn it is of the two. (spawn_offspring makes it so.)
void Game::tame_offspring(u32 row, Offspring& young) const {
    young.tame = is_tame(row);
    if (young.tame) young.owner = owner_ref(row);
}

// DyeColor.getMixedColor: what a recipe makes of the two dyes, else one of the two.
u8 Game::mixed_dye(u8 one, u8 other) {
    const u8 mixed = mobs::kDyeMix[one][other];
    return mixed != mobs::kNoMix ? mixed : random_int(2) != 0 ? one : other;
}

// ---------------------------------------------------------------------------- its tag

// readAdditionalSaveData: "Owner" and "Sitting" - one that is somebody's is tame, and nobody else is.
void Game::read_tame_tag(nbt::Tag tag, entity::Cold& c) {
    c.owner = {};
    c.owner.some = uuid_of(tag.get("Owner"), c.owner.id);
    c.told_to_sit = bool_or(tag, "Sitting", false);
    c.tame = static_cast<u8>((c.owner.some ? entity::tame::kTame : 0) | (c.told_to_sit ? entity::tame::kSits : 0));
}

// ...and behind it, once the entity is what the tag says: "setTame(true, false)" of one that is somebody's, "setTame(false,
// true)" of any other.
void Game::tame_loaded(u32 row) {
    namespace ed = proto::gen::entity_data;
    if (const entity::Cold* c = ents_.cold(row); c && (c->tame || c->owner.some))
        ents_.dirty[row] |= 1u << ed::tamable_animal::kFlags | 1u << ed::tamable_animal::kOwneruuid;
    const bool tame = is_tame(row);
    set_tame(row, tame, !tame);
}

void Game::write_tame_tag(u32 row, nbt::Writer& w, bool all) const {
    const entity::Cold* c = ents_.cold(row);
    if (c && c->owner.some) put_uuid(w, "Owner", c->owner.id);
    if (const bool sits = c && c->told_to_sit; all || sits) w.put_byte("Sitting", sits);
}

// ---------------------------------------------------------------------------- its death

// die, ahead of LivingEntity's: "if (level.getGameRules().get(SHOW_DEATH_MESSAGES) && getOwner() instanceof ServerPlayer player)
// player.sendSystemMessage(getCombatTracker().getDeathMessage())". An owner in another dimension is told there: by a note, a loop
// later.
void Game::tell_owner_of_death(u32 row) {
    const entity::Ref owner = owner_ref(row);
    if (LIKELY(!owner.some) || !show_death_messages_) return;
    if (const u32 who = owner_of(row); who != kNone) {
        if (who < players_.size()) system_message(who, death_message(row));
        return;
    }
    // One that left in this very loop is out of the level, and not on the others' list yet: it reads it where it arrives
    // (Departure::after) - vanilla has it there already.
    entity::Ref leaver = owner;
    if (const u32 who = referred(leaver, true); who < players_.size()) {
        if (dirty_[who] & kLeaving) system_message(who, death_message(row));
        return;
    }
    if (!others_.who(owner.id)) return;
    base::ByteBuf message;
    death_message(row).encode(message);
    Note note;
    note.kind = Note::kSays;
    note.to = Note::kWhoHas;
    note.who_hi = owner.id.hi, note.who_lo = owner.id.lo;
    send_note(note, {message.data, message.len});
}

// A message for a player of this game from another one: ServerPlayer.sendSystemMessage. (Who is out of the level - dead, and not
// back yet - is nobody to EntityReference.getEntity: "resolved.isRemoved()".)
void Game::say_to(const Note& note, std::span<const u8> message) {
    const Uuid who{note.who_hi, note.who_lo};
    u32 pi = 0;
    while (pi < players_.size() && !(players_[pi].uuid == who)) ++pi;
    if (pi == players_.size() || (dirty_[pi] & kLeaving)) {
        // It has left this game since: the hub knows for where. (One that is nowhere is not asked for for ever.)
        if (note.hops >= 3) return;
        Note again = note;
        ++again.hops;
        return send_note(again, message);
    }
    if (note.whole == Note::kFrame) return tell_one(pi, Tell{Tell::kChatFull}, message);
    if (note.whole == Note::kWords) {
        if (begin_heard_chat(message, chat::Relay::Reach::kSome)) chat_one(pi);
        return;
    }
    if ((ents_.flags[pi] & entity::flag::kGone) || chat_visibility_[pi] == sb::ClientInformation::kChatHidden) return;
    try_write_packet(out(pi), players_[pi].threshold, cb::SystemChatComponent{message, false});
}

// ---------------------------------------------------------------------------- whom it hurt last, and what hurt it

// LivingEntity.setLastHurtMob(entity): one that lives, else none - and since when, in its own ticks, either way.
void Game::hurt_somebody(u32 row, u32 target) {
    entity::Vitals& v = vitals_of(row);
    v.hurt_mob = target != kNone && living(target) ? ents_.handle(target) : 0;
    v.hurt_mob_tick = tick_count(row);
}

// getLastHurtMob: for as long as that lives (baseTick: "if (lastHurtMob != null && !lastHurtMob.isAlive()) lastHurtMob = null") -
// a player that has come back from its death since is another. getLastHurtMobTimestamp stays what it was.
u32 Game::last_hurt_mob(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size() || !movers_[slot].vitals.hurt_mob) return kNone;
    entity::Vitals& v = movers_[slot].vitals;
    const u32 at = in_level(ents_.resolve(v.hurt_mob));
    if (at == kNone || !(health(at) > 0.0f) || back_since(at, row, java_sub(tick_count(row), v.hurt_mob_tick))) {
        v.hurt_mob = 0;
        return kNone;
    }
    return at;
}

i32 Game::last_hurt_mob_tick(u32 row) const {
    const u32 slot = ents_.slot[row];
    return slot < movers_.size() ? movers_[slot].vitals.hurt_mob_tick : 0;
}

// getLastDamageSource(ticks): "level().getGameTime() - lastDamageStamp <= ticks ? lastDamageSource : null"
const gen::damage::Type* Game::last_damage(u32 row, u64 within) const {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return nullptr;
    const entity::Vitals& v = movers_[slot].vitals;
    if (!v.has_last_damage || time_ - v.last_damage_stamp > within) return nullptr;
    return &gen::damage::kTypes[v.last_damage_type];
}

}  // namespace server
