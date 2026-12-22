// SPDX-License-Identifier: GPL-3.0-or-later
// Leads (26.3): net.minecraft.world.entity.Leashable, with what Mob and PathfinderMob make of it, Entity.interact, the knot
// a lead makes on a fence (LeashFenceKnotEntity, BlockAttachedEntity), and LeadItem.bindPlayerMobs. The rules, and who calls
// what is here, are docs/conventions/leashes.md; the pull itself is phys/leash.hpp's; who can be led is generated
// (tools/mcgen/gen_leashes.py).
//
//   lead_to, let_go   Leashable.setLeashedTo; dropLeash and removeLeash. Beside them only a tag that is read
//                     (save/entity_tags.cpp), a mob that becomes another and one that is gone write Store::leads
//   tick_leash        Leashable.tickLeash, of who has a lead: from Entity.baseTick, behind all else of it
//   tick_still_leads  ...of who has one and no tick of its own here (a bee, a squid): it is not pulled
//   leash_interact    a hand on an entity
//   knot_interact     ...on a knot
//   bind_led          ...on a fence
//   shear_leads       Entity.shearOffAllLeashConnections
//   drop_all_leads    dropAllLeashConnections
//   make_knot, knot_at, tick_knot, hurt_knot, take_knot
//   holder_*          a player who holds leads leaves the level: vanilla's lead has hold of the object
//
// What is NOT here:
//   * HappyGhast.notifyLeashHolder and its onElasticLeashPull: it has no mind here; what four leads hold (a camel, a sniffer: by
//     one that can hold four) is pulled as it is there;
//   * mob_griefing, whose rule is as it is made;
//   * the statistic and the advancement of who used the item.
#include "server/entities/leashes.hpp"

#include <cmath>

#include "phys/leash.hpp"
#include "phys/physics.hpp"
#include "server/mobs/goals.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LEASHES_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace leashes = proto::gen::leashes;
namespace gp = proto::gen::physics;
namespace events = proto::gen::game_event;

namespace {

constexpr u32 kNone = entity::kNone;

// AABB.getCenter: "Mth.lerp(0.5, min, max)".
void centre_of(const world::Aabb& box, double at[3]) {
    for (u32 a = 0; a < 3; ++a) at[a] = box.min[a] + 0.5 * (box.max[a] - box.min[a]);
}

bool is_fence(world::BlockState s) { return world::block_info_of(s).kind == gen::block_kind::kFence; }  // BlockTags.FENCES

BlockPos block_at(double x, double y, double z) { return {floor_int(x), floor_int(y), floor_int(z)}; }

}  // namespace

// ---------------------------------------------------------------------------- may it be led?

// Leashable.canBeLeashed, by its class.
bool Game::can_be_leashed(u32 row) const {
    if (row < players_.size()) return false;
    const u32 type = ents_.type[row];
    const leashes::Row& r = leashes::kRows[type];
    if (!(r.flags & leashes::kLeashable)) return false;  // (a mob, a boat: a raft and a chest boat too)
    const auto mob_sits_on = [&](u32 on) {               // isMobControlled: "getFirstPassenger() instanceof Mob"
        const u32 who = ents_.mounted(on) ? first_passenger(on) : kNone;
        return who != kNone && entity_type::kInfo[ents_.type[who]].mob;
    };
    switch (r.can) {
        case leashes::kCanAlways: return true;
        // Wolf.isAngry, AbstractNautilus.isAggravated: none of them has a mind here to be angry with.
        case leashes::kCanUnlessAngry: return type != entity_type::kZombieNautilus || !mob_sits_on(row);
        case leashes::kCanUnlessMobRides:  // "!isMobControlled()" - and ZombieHorse's: "isTamed() || ..."
            return !mob_sits_on(row) || (type == entity_type::kZombieHorse && ents_.horse_flag(row, entity::horse::kTame));
        case leashes::kCanWithBody: {  // SulfurCube.hasBodyItem
            const entity::Cold* c = ents_.cold(row);
            return c && !c->worn[item::equip::kBody].empty();
        }
        default: return false;
    }
}

// Leashable.leashDistanceTo: from the middle of the holder's box to the middle of its own.
double Game::leash_distance(u32 row, u32 holder) const {
    double from[3], to[3];
    centre_of(box_of(holder), from), centre_of(box_of(row), to);
    const double x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2];
    return std::sqrt(x * x + y * y + z * z);
}

// Leashable.canHaveALeashAttachedTo(entity)
bool Game::can_lead(u32 row, u32 holder) const {
    return row != holder && leash_distance(row, holder) <= leashes::kRows[ents_.type[row]].snap && can_be_leashed(row);
}

// Leashable.leashableInArea: who about `centre` is led by `holder`, as handles - what is done to them moves rows.
void Game::led_in(const double centre[3], entity::Handle holder, std::vector<entity::Handle>& out) {
    out.clear();
    if (LIKELY(ents_.leads.none())) return;
    world::Aabb area;
    for (u32 a = 0; a < 3; ++a) area.min[a] = centre[a] - leash::kArea / 2.0, area.max[a] = centre[a] + leash::kArea / 2.0;
    ents_.leads.each([&](u32 slot, const entity::Lead& lead) {
        if (lead.at != entity::Lead::kHeld || lead.holder != holder) return;
        if (const u32 row = ents_.by_slot(slot); row != kNone && world::intersects(area, box_of(row)))
            out.push_back(ents_.handle(row));
    });
}

// "Leashable.leashableInArea(entity, l -> l.getLeashHolder() == holder)"; of the holder itself: leashableLeashedTo.
void Game::led_about(u32 row, entity::Handle holder, std::vector<entity::Handle>& out) {
    double centre[3];
    centre_of(box_of(row), centre);
    led_in(centre, holder, out);
}

// ---------------------------------------------------------------------------- on a lead, and off it

// "sendToTrackingPlayers(entity, new ClientboundSetEntityLinkPacket(entity, leashHolder))"
void Game::tell_lead(u32 row, i32 holder_id) {
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::SetEntityLink{ents_.net_id(row), holder_id});
    tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
}

// Entity.playSound(sound): at a volume and a pitch of one.
void Game::lead_sound(u32 row, u32 sound) {
    if (!silent(row))
        play_sound(sound, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
}

// holder.notifyLeasheeRemoved(entity): a knot that holds nobody any more (within the area it is asked in) is gone.
void Game::led_no_more(entity::Handle holder) {
    const u32 row = ents_.resolve(holder);
    if (row == kNone || row < players_.size() || ents_.type[row] != entity_type::kLeashKnot) return;
    std::vector<entity::Handle> led;
    led_about(row, holder, led);
    if (led.empty()) remove_entity(ents_.slot[row]);
}

// Leashable.setLeashedTo(holder, true): whoever is in `slot` is led by `holder`. (Rows move, where it was tied to a knot: that
// may be gone of it.)
void Game::lead_to(u32 slot, u32 holder) {
    const entity::Lead* had = ents_.leads.find(slot);
    const entity::Handle old = had && had->at == entity::Lead::kHeld ? had->holder : 0, now = ents_.handle(holder);
    const i32 holder_id = ents_.net_id(holder);
    entity::Lead& lead = ents_.leads.make(slot);  // (the one it had keeps how fast it turns: LeashData.setLeashHolder)
    lead.at = entity::Lead::kHeld;
    lead.player = holder < players_.size();
    lead.knot = ents_.type[holder] == entity_type::kLeashKnot;
    lead.net_id = holder_id;
    lead.holder = now;
    lead.who = ents_.uuid[holder];
    const BlockPos at = block_at(ents_.x[holder], ents_.y[holder], ents_.z[holder]);
    lead.block[0] = at.x, lead.block[1] = at.y, lead.block[2] = at.z;
    if (old != 0 && old != now) led_no_more(old);
    const u32 row = ents_.by_slot(slot);
    tell_lead(row, holder_id);
    wake(slot);
    if (UNLIKELY(is_passenger(row))) stop_riding(row);  // "if (entity.isPassenger()) entity.stopRiding()"
}

// Leashable.dropLeash - and removeLeash, which leaves no lead behind (`item`). False: nobody holds it.
bool Game::let_go(u32 slot, bool item) {
    const entity::Lead* lead = ents_.leads.find(slot);
    if (!lead || !lead->held()) return false;
    const entity::Handle holder = lead->at == entity::Lead::kHeld ? lead->holder : 0;
    ents_.leads.drop(slot);
    led_asked_.drop(slot);
    ents_.homes.drop(slot);  // Mob.onLeashRemoved: clearHome
    u32 row = ents_.by_slot(slot);
    // spawnAtLocation(level, Items.LEAD)
    if (item) spawn_item(ItemStack(gen::item::kLead, 1), ents_.x[row], ents_.y[row], ents_.z[row], 10);
    row = ents_.by_slot(slot);
    tell_lead(row, 0);
    if (holder != 0) led_no_more(holder);
    return true;
}

// Who of `led` may be is led by the one in `holder` from now on. True: somebody is.
bool Game::hand_over(std::span<const entity::Handle> led, u32 holder) {
    bool any = false;
    for (const entity::Handle who : led) {
        const u32 row = ents_.resolve(who), to = ents_.by_slot(holder);
        if (row == kNone || to == kNone || !can_lead(row, to)) continue;
        lead_to(ents_.slot[row], to);
        any = true;
    }
    return any;
}

// Who holds the one in `slot`, and whoever sits on it, by a lead: what is to be told once they are gone from here (removeLeash).
void Game::holders_of(u32 slot, std::vector<entity::Handle>& out) {
    std::vector<u32> all;
    group_of(slot, all);
    for (const u32 who : all)
        if (const entity::Lead* lead = ents_.leads.find(who); lead && lead->at == entity::Lead::kHeld && lead->holder != 0)
            out.push_back(lead->holder);
}

// ---------------------------------------------------------------------------- the tick

// Entity.canInteractWithLevel: "isAlive() && !isRemoved() && !isSpectator()"
bool Game::holds_leads(u32 row) const {
    return alive(row) && !(ents_.flags[row] & entity::flag::kGone) && !(row < players_.size() && players_[row].spectator());
}

// Leashable.restoreLeashFromSave: whom its tag names is looked for in each of its first hundred ticks - then a lead lies where
// it is. (It keeps its home then: setLeashData(null) is all that is done.)
void Game::restore_lead(u32 slot) {
    const entity::Lead said = *ents_.leads.find(slot);
    const u32 row = ents_.by_slot(slot);
    if (said.at == entity::Lead::kSaid) {
        if (const u32 holder = entity_with(said.who); holder != kNone) return lead_to(slot, holder);
    } else {
        // LeashFenceKnotEntity.getOrCreateKnot(level, pos): whether or not there is a fence.
        const BlockPos pos{said.block[0], said.block[1], said.block[2]};
        double at[3], own[3];
        leash::knot_place(pos, at);
        centre_of(box_of(row), own);
        const double x = at[0] - own[0], z = at[2] - own[2];
        const double y = at[1] + static_cast<double>(entity_type::kInfo[entity_type::kLeashKnot].height) * 0.5 - own[1];
        if (alive(row) && std::sqrt(x * x + y * y + z * z) > leashes::kRows[ents_.type[row]].snap) {
            // The knot would be made, the lead snap in this very tick, and the knot be gone again: it is not made. (A tag may
            // name a place that is nowhere.)
            play_sound(gen::sound::kItemLeadBreak, cb::Sound::kSourceNeutral, at[0], at[1], at[2], 1.0f, 1.0f);
            ents_.leads.find(slot)->at = entity::Lead::kHeld;  // (by nobody: holder is 0)
            lead_snaps(slot);
            return;
        }
        u32 knot = knot_at(pos);
        if (knot == kNone && LIKELY(!ents_.full())) knot = make_knot(pos);
        if (knot != kNone) return lead_to(slot, knot);
    }
    if (tick_count_in_turn(slot) > leash::kWaits) {
        ents_.leads.drop(slot);
        spawn_item(ItemStack(gen::item::kLead, 1), ents_.x[row], ents_.y[row], ents_.z[row], 10);
    }
}

// leashTooFarBehaviour: Leashable's and Mob's.
void Game::lead_snaps(u32 slot) {
    let_go(slot, true);
    if (ai::Mind* mind = mind_of(slot)) mind->disabled |= ai::kFlagMove;  // goalSelector.disableControlFlag(Goal.Flag.MOVE)
}

// tickLeash down to "leashHolder != null && leashHolder.level() == entity.level()": the row of who holds it, or kNone - nobody
// does (any more), or a player who is in another dimension, and nothing more is done in this tick. Rows may have moved.
u32 Game::lead_holder(u32 slot) {
    const entity::Lead* lead = ents_.leads.find(slot);
    if (!lead) return kNone;
    if (!lead->held()) {
        restore_lead(slot);
        lead = ents_.leads.find(slot);
        if (!lead || !lead->held()) return kNone;
    }
    const u32 row = ents_.by_slot(slot);
    const bool gone = !alive(row);  // "!entity.canInteractWithLevel()": what dies lets go
    const u32 holder = lead->at == entity::Lead::kHeld ? ents_.resolve(lead->holder) : kNone;
    // A player on the way to another dimension is out of this level already, and as much alive as before.
    const bool away = lead->at == entity::Lead::kAway ||
                      (holder != kNone && holder < players_.size() && (ents_.flags[holder] & entity::flag::kGone) &&
                       (dirty_[holder] & kLeaving) && !players_[holder].dead && !players_[holder].respawn_whole);
    if (away && !gone) return kNone;
    if (gone || holder == kNone || !holds_leads(holder)) {
        let_go(slot, true);  // (GameRules.ENTITY_DROPS is as it is made)
        return kNone;
    }
    return holder;
}

// PathfinderMob.whenLeashedTo: "setHomeTo(leashHolder.blockPosition(), (int) leashElasticDistance() - 1)".
void Game::home_at_holder(u32 slot, u32 holder, const double elastic) {
    const BlockPos at = block_at(ents_.x[holder], ents_.y[holder], ents_.z[holder]);
    entity::Home& home = ents_.homes.make(slot);
    home.at[0] = at.x, home.at[1] = at.y, home.at[2] = at.z;
    home.radius = static_cast<i32>(elastic) - 1;
}

// Entity.getKnownMovement: how fast it is - `own` -, or the player who steers it goes; and ServerPlayer's: how it last said it
// went, but where it sits on what another steers, as that does.
void Game::known_movement(u32 row, const double own[3], double out[3]) const {
    if (UNLIKELY(ents_.mounted(row))) {
        if (row < players_.size()) {
            const u32 on = vehicle_of(row);
            if (on != kNone && controlling_passenger(on) != row) {
                const double its[3] = {ents_.vx[on], ents_.vy[on], ents_.vz[on]};
                return known_movement(on, its, out);  // (which is no player: at most once more, for who steers that)
            }
        } else if (const u32 driver = driver_of(row); driver != kNone && alive(row)) {
            row = driver;
        }
    }
    const double* const v = row < players_.size() ? players_[row].known : own;
    for (u32 a = 0; a < 3; ++a) out[a] = v[a];
}

// Leashable.tickLeash, of one that moves: `m` is its motion as its base tick left it. Rows and Movers may have moved.
void Game::tick_leash(u32 slot, const phys::World& w, const phys::Kind& kind, phys::Motion& m) {
    const u32 holder = lead_holder(slot);
    if (holder == kNone) return;
    const u32 row = ents_.by_slot(slot);
    entity::Lead& lead = *ents_.leads.find(slot);
    const leashes::Row& type = leashes::kRows[ents_.type[row]];
    const double distance = leash_distance(row, holder);
    if (type.flags & leashes::kPathfinder) home_at_holder(slot, holder, type.elastic);
    double momentum = lead.angular_momentum;
    if (distance > type.snap) {
        play_sound(gen::sound::kItemLeadBreak, cb::Sound::kSourceNeutral, ents_.x[holder], ents_.y[holder], ents_.z[holder], 1.0f,
                   1.0f);
        lead_snaps(slot);
    } else {
        phys::Body& b = movers_[slot].body;
        const PoseSize held = size_of(holder);
        ai::Mind* const mind = mind_of(slot);
        // Leashable.getHolderMovement: "mob.isNoAi() ? Vec3.ZERO : getKnownMovement()"
        const auto movement = [&](u32 who, const double v[3], double out[3]) {
            if (who >= players_.size() && no_ai(who) && (leashes::kRows[ents_.type[who]].flags & leashes::kMob))
                out[0] = out[1] = out[2] = 0.0;
            else
                known_movement(who, v, out);
        };
        phys::LeashEnd led{{m.pos[0], m.pos[1], m.pos[2]}, {}, kind.width, kind.height, ents_.yaw[row]};
        phys::LeashEnd end{{ents_.x[holder], ents_.y[holder], ents_.z[holder]}, {}, held.width, held.height, ents_.yaw[holder]};
        const double of_holder[3] = {ents_.vx[holder], ents_.vy[holder], ents_.vz[holder]};
        movement(row, m.vel, led.moves);
        movement(holder, of_holder, end.moves);
        const bool quad = (type.flags & leashes::kQuad) && (leashes::kRows[ents_.type[holder]].flags & leashes::kQuadHolder);
        double add[3];
        if (distance > type.elastic - static_cast<double>(held.width) - static_cast<double>(kind.width) &&
            phys::leash_pull(led, m.vel, end, type.elastic, quad, add, momentum)) {
            if (std::isfinite(add[0]) && std::isfinite(add[1]) && std::isfinite(add[2]))  // Entity.addDeltaMovement
                for (u32 a = 0; a < 3; ++a) m.vel[a] = m.vel[a] + add[a];
            // onElasticLeashPull: Entity.checkFallDistanceAccumulation; AbstractHorse's; Camel's.
            if (m.vel[1] > leash::kMomentBelow && b.fall_distance > 1.0) b.fall_distance = 1.0;
            if (UNLIKELY(mind != nullptr) &&
                UNLIKELY(mobs::kMobs[mobs::kMobOf[ents_.type[row]]].classes & mobs::kClassAbstractHorse)) {
                if (ents_.horse_flag(row, entity::horse::kEating)) ents_.set_horse_flag(row, entity::horse::kEating, false);
                MobTick t = tick_of(slot, row, *mind, kind);
                if (entity::is_camel(ents_.type[row]) && ents_.last_pose_tick(row) < 0 && !camel_in_transition(row) &&
                    camel_can_change_pose(t))
                    camel_stand_up(row);
            }
        } else if ((type.flags & leashes::kStaysClose) && mind && !panicking(row)) {
            // PathfinderMob.closeRangeLeashBehaviour. (Of one that has no mind nothing walks.)
            mind->disabled &= static_cast<u8>(~ai::kFlagMove);
            double to[3];
            phys::close_range(m.pos, end.at, to);
            MobTick t = tick_of(slot, row, *mind, kind);
            // (In every tick, and a search each time in vanilla: the ones that would find what the last one found are not made.)
            ai::nav_move_to_again(led_asked_.make(slot), t.way(), t.goer(), t.env, to[0], to[1], to[2], 1, type.follow);
        }
        lead.angular_momentum = momentum * static_cast<double>(phys::angular_friction(w, m, b));
    }
    // "entity.setYRot((float) ((double) entity.getYRot() - leashData.angularMomentum))" - the pull's part in it, and before the
    // friction. (Entity.setYRot takes no angle that is not finite.)
    const u32 now = ents_.by_slot(slot);
    if (const float yaw = static_cast<float>(static_cast<double>(ents_.yaw[now]) - momentum); std::isfinite(yaw))
        ents_.yaw[now] = yaw;
}

// ...and of those that have no tick of their own here: they are looked for, let go of, and out of reach where the holder walks
// away.
void Game::tick_still_leads() {
    still_leads_.clear();
    ents_.leads.each([&](u32 slot, const entity::Lead&) {
        if (movers_[slot].kind != gp::kMoverLiving && movers_[slot].kind != gp::kMoverBoat) still_leads_.push_back(slot);
    });
    for (const u32 slot : still_leads_) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) continue;
        if (UNLIKELY(!ticks_where_it_is(row))) {
            // Its ticks do not count on there (passed_by), nor those a holder is looked for in. (Who has effects as well has been
            // passed by already: tick_untickable_effects.)
            if (movers_[slot].kind == gp::kMoverNone && !movers_[slot].effects_queued) ++movers_[slot].born;
            continue;
        }
        const u32 holder = lead_holder(slot);
        if (holder == kNone) continue;
        const u32 now = ents_.by_slot(slot);
        const leashes::Row& type = leashes::kRows[ents_.type[now]];
        if (type.flags & leashes::kPathfinder) home_at_holder(slot, holder, type.elastic);
        if (!(leash_distance(now, holder) > type.snap)) continue;
        play_sound(gen::sound::kItemLeadBreak, cb::Sound::kSourceNeutral, ents_.x[holder], ents_.y[holder], ents_.z[holder], 1.0f,
                   1.0f);
        lead_snaps(slot);
    }
}

// ---------------------------------------------------------------------------- shears

// Entity.dropAllLeashConnections(player): it is let go of, and lets go of all it leads. `by`: kNone for nobody.
bool Game::drop_all_leads(u32 row, u32 by) {
    if (LIKELY(ents_.leads.none())) return false;
    const u32 slot = ents_.slot[row];
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};  // (a knot is gone with the last it holds)
    std::vector<entity::Handle> led;
    led_about(row, ents_.handle(row), led);
    bool any = !led.empty();
    any |= let_go(slot, true);
    for (const entity::Handle who : led)
        if (const u32 one = ents_.resolve(who); one != kNone) let_go(ents_.slot[one], true);
    if (any) game_event(events::kShear, at[0], at[1], at[2], by);
    return any;
}

// Entity.shearOffAllLeashConnections(player): ...and it is heard.
bool Game::shear_leads(u32 row, u32 by) {
    const BlockPos at = block_at(ents_.x[row], ents_.y[row], ents_.z[row]);
    const u32 source = gp::kEntity[ents_.type[by != kNone ? by : row]].sound_source;
    if (!drop_all_leads(row, by)) return false;
    play_sound(gen::sound::kItemShearsSnip, source, at.x + 0.5, at.y + 0.5, at.z + 0.5, 1.0f, 1.0f);
    return true;
}

// ---------------------------------------------------------------------------- a hand

// Entity.interact, of whatever it is: whom the player leads is led by it, who sneaks; what is led by it and what leads it is cut
// off, by shears; it is let go of, by who holds it; it is put on the lead in the hand. kPass: none of these, and it is asked
// itself.
Game::Used Game::leash_interact(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const u32 slot = ents_.slot[row];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const u32 item = held.empty() ? 0 : held.item();
    const auto baby = [&] {  // LivingEntity.isBaby
        const entity::Cold* c = ents_.cold(row);
        return c && is_small(row, *c);
    };
    if (p.shift && !ents_.leads.none() && can_be_leashed(row) && alive(row) && !baby()) {
        std::vector<entity::Handle> led;
        led_about(row, ents_.handle(pi), led);
        if (!led.empty() && hand_over(led, slot)) {
            row = ents_.by_slot(slot);
            game_event(events::kEntityAction, block_at(ents_.x[row], ents_.y[row], ents_.z[row]), pi);
            lead_sound(row, gen::sound::kItemLeadTied);
            return Used::kSuccessServer;
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    }
    if (item == gen::item::kShears && shear_leads(row, pi)) {
        hurt_and_break(pi, hand, 1);
        return Used::kSuccess;
    }
    // (Here shears take what a Mob wears: Game::shear_equipment, which interact_on asks behind this. No shears untie or tie.)
    if (!alive(row) || row < players_.size()) return Used::kPass;
    const entity::Lead* lead = ents_.leads.find(slot);
    if (lead && lead->at == entity::Lead::kHeld && lead->holder == ents_.handle(pi)) {
        let_go(slot, !p.instabuild());  // "if (player.hasInfiniteMaterials()) removeLeash(); else dropLeash()"
        row = ents_.by_slot(slot);
        game_event_of(events::kEntityInteract, row, pi);
        lead_sound(row, gen::sound::kItemLeadUntied);
        return Used::kSuccess;
    }
    if (item != gen::item::kLead || (lead && lead->held() && lead->player) || !can_lead(row, pi)) return Used::kPass;
    let_go(slot, true);
    lead_to(slot, pi);
    lead_sound(ents_.by_slot(slot), gen::sound::kItemLeadTied);
    consume(pi, hand);  // "itemStack.shrink(1)" - and Player.interactOn gives a creative player its count back
    return Used::kSuccessServer;
}

// LeashFenceKnotEntity.interact: shears cut all it holds; whom the player leads is tied to it; else, if the player does not
// sneak, it takes whom the knot holds.
Game::Used Game::knot_interact(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const u32 slot = ents_.slot[row];
    const entity::Handle knot = ents_.handle(row);
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const bool quiet = silent(row);
    if (!held.empty() && held.item() == gen::item::kShears && shear_leads(row, pi)) {
        hurt_and_break(pi, hand, 1);
        return Used::kSuccess;
    }
    std::vector<entity::Handle> led;
    led_about(pi, ents_.handle(pi), led);
    bool any = hand_over(led, slot);
    if (!any && !p.shift) {
        led_about(ents_.by_slot(slot), knot, led);
        any = hand_over(led, ents_.slot[pi]);
    }
    if (!any) return Used::kPass;  // ("super.interact": Entity's, which has nothing for what is no Leashable but the shears)
    // (It may be gone: the last it held was taken. Vanilla's goes on being heard where it was.)
    game_event(events::kBlockAttach, at[0], at[1], at[2], pi);
    if (!quiet)
        play_sound(gen::sound::kItemLeadTied, gp::kEntity[entity_type::kLeashKnot].sound_source, at[0], at[1], at[2], 1.0f, 1.0f);
    return Used::kSuccess;
}

// LeadItem.bindPlayerMobs: whom the player leads is tied to the fence at `pos` - the click of the fence, whatever the hand holds
// (FenceBlock.useWithoutItem), and that of a lead (LeadItem.useOn).
Game::Used Game::bind_led(u32 pi, BlockPos pos) {
    if (LIKELY(ents_.leads.none()) || !is_fence(world_.block(pos.x, pos.y, pos.z))) return Used::kPass;
    const double centre[3] = {static_cast<double>(pos.x) + 0.5, static_cast<double>(pos.y) + 0.5,
                              static_cast<double>(pos.z) + 0.5};
    std::vector<entity::Handle> led;
    led_in(centre, ents_.handle(pi), led);
    if (led.empty()) return Used::kPass;
    u32 knot = knot_at(pos);
    const bool made = knot == kNone;
    if (made) {
        if (UNLIKELY(ents_.full())) return Used::kPass;
        knot = make_knot(pos);
    }
    const u32 slot = ents_.slot[knot];
    if (hand_over(led, slot)) {
        lead_sound(ents_.by_slot(slot), gen::sound::kItemLeadTied);  // playPlacementSound
        game_event(events::kBlockAttach, pos, pi);
        return Used::kSuccessServer;
    }
    if (made) remove_entity(slot);
    return Used::kPass;
}

// ---------------------------------------------------------------------------- the knot

// LeashFenceKnotEntity.getKnot(level, pos)
u32 Game::knot_at(BlockPos pos) const {
    if (type_count(entity_type::kLeashKnot) == 0) return kNone;
    double at[3];
    leash::knot_place(pos, at);
    u32 found = kNone;
    const i32 gx = push_cell_of(at[0]), gz = push_cell_of(at[2]);
    still_grid_.for_each(gx, gz, gx, gz, [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (ents_.type[row] == entity_type::kLeashKnot && block_at(ents_.x[row], ents_.y[row], ents_.z[row]) == pos) found = row;
    });
    return found;
}

// LeashFenceKnotEntity.createKnot(level, pos): its row. (Who calls it has asked whether there is room for another entity.)
u32 Game::make_knot(BlockPos pos) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    double at[3];
    leash::knot_place(pos, at);
    entity::Store::Moves moved;
    const u32 slot = ents_.slot[tracker_.spawn(entity_type::kLeashKnot, false, uuid, at[0], at[1], at[2], 0.0f, 0, moved)];
    enter_still_grid(slot, at[0], at[2], entity_type::kInfo[entity_type::kLeashKnot].width);
    const u32 row = ents_.by_slot(slot);
    // Its place in the pass over the entities is behind whoever was there before it. (Not by start_ticking: nothing moves it, and
    // the Mover it has is the grid's already.)
    movers_[slot].born = next_pass();
    movers_[slot].order = static_cast<u32>(tick_order_.size());
    tick_order_.push_back(slot | kAsleep | kAsleepKnot);
    return row;
}

// BlockAttachedEntity.tick: "if (ticksSinceLastCheck++ >= 100)" - in every hundred and first of its ticks it looks whether its
// fence is there. (checkBelowWorld: none is ever below it.) In its turn among the entities: whoever is older - as a rule all that
// it holds, for it was made for one of them - has had its own by then, and is off its lead a tick after the knot is gone; who is
// younger, in the same.
void Game::tick_knot(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    if (!ticks_where_it_is(row)) {
        ++movers_[slot].born;  // (it is no older for it: Game::passed_by)
        return;
    }
    if (LIKELY((entity_tick_ - movers_[slot].born + 1) % leash::kKnotLooks != 0)) return;
    const BlockPos at = block_at(ents_.x[row], ents_.y[row], ents_.z[row]);
    if (!is_fence(world_.block(at.x, at.y, at.z))) take_knot(row, false, kNone);
}

// BlockAttachedEntity.hurtServer, whatever the damage - and skipAttackInteraction, a player's hand. False: it takes nothing.
bool Game::hurt_knot(u32 row, const DamageSource& source) {
    if (invulnerable_to_base(row, source)) return false;
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    take_knot(row, true, by);
    return true;
}

// "this.discard(); this.dropItem(level, null)" - or, of one that is hit, "this.kill(level, source.getEntity())" first. What it
// held falls off its lead with its next tick: nobody holds it.
void Game::take_knot(u32 row, bool killed, u32 by) {
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const bool quiet = silent(row);
    if (killed)
        kill_entity(row, by);
    else
        remove_entity(ents_.slot[row]);
    if (!quiet)
        play_sound(gen::sound::kItemLeadUntied, gp::kEntity[entity_type::kLeashKnot].sound_source, at[0], at[1], at[2], 1.0f,
                   1.0f);
}

// ---------------------------------------------------------------------------- what is kept

// Mob.addAdditionalSaveData: writeLeashData - whose it is, by its UUID; of a knot, which is not saved, the block it is at; of who
// has not been found yet, as the tag said it - and its home, where it has one. (What is read is entity_tags.cpp's.)
void Game::write_leash_tag(u32 row, nbt::Writer& w) const {
    const u32 slot = ents_.slot[row];
    if (const entity::Lead* lead = ents_.leads.find(slot)) {
        if (lead->held() ? lead->knot : lead->at == entity::Lead::kFence) {
            w.put_int_array("leash", lead->block);
        } else {
            w.begin_compound("leash");
            put_uuid(w, "UUID", lead->who);
            w.end_compound();
        }
    }
    if (const entity::Home* home = ents_.homes.find(slot)) {
        w.put_int("home_radius", home->radius);
        // (Creaking.addAdditionalSaveData writes its heart under the same name, behind it: that is what there is then.)
        if (!heart_bound(row)) w.put_int_array("home_pos", home->at);
    }
}

// ---------------------------------------------------------------------------- a holder who is elsewhere

// A lead has hold of the player itself, wherever that is. `pi` leaves this level for another - `lives`: as it is, or as one that
// died, or saw the credits, and is another ServerPlayer from there on: who is led by it is let go of with its next tick.
void Game::holder_leaves(u32 pi, bool lives) {
    if (LIKELY(ents_.leads.none())) return;
    const entity::Handle who = ents_.handle(pi);
    ents_.leads.each([&](u32, entity::Lead& lead) {
        if (lead.at != entity::Lead::kHeld || lead.holder != who) return;
        lead.at = lives ? entity::Lead::kAway : entity::Lead::kHeld;
        lead.holder = 0;
    });
}

// ...and is back.
void Game::holder_is_back(u32 pi) {
    if (LIKELY(ents_.leads.none())) return;
    ents_.leads.each([&](u32, entity::Lead& lead) {
        if (lead.at != entity::Lead::kAway || !(lead.who == ents_.uuid[pi])) return;
        lead.at = entity::Lead::kHeld;
        lead.holder = ents_.handle(pi);
        lead.net_id = ents_.net_id(pi);
    });
}

// ...or died where it is, or left the server.
void Game::holder_is_lost(const Uuid& who) {
    if (LIKELY(ents_.leads.none())) return;
    ents_.leads.each([&](u32, entity::Lead& lead) {
        if (lead.at == entity::Lead::kAway && lead.who == who) lead.at = entity::Lead::kHeld, lead.holder = 0;
    });
}

}  // namespace server
