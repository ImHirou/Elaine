// SPDX-License-Identifier: GPL-3.0-or-later
// Who comes on whom: what the finalizeSpawn of a mob makes beside it, and who sits on which of the two
// (docs/conventions/riding.md, "Who comes on whom"). What the one then has the other do is Mob's: server/mobs/mobs.cpp.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Zombie.finalizeSpawn          a young one - a zombie, a husk, a drowned, a zombified piglin, a zombie villager - on a chicken
//   Spider.finalizeSpawn          a skeleton on a spider
//   Husk.finalizeSpawn            a husk on a camel husk, a parched behind it
//   Drowned.finalizeSpawn         a drowned with a trident on a zombie nautilus
//   ZombieHorse.finalizeSpawn     a zombie with a spear on a zombie horse
//   Chicken.setChickenJockey, isChickenJockey, removeWhenFarAway
//   ConversionType.SINGLE.convert, of who rides and who is ridden
//
// A mob that comes with another is finalized for the same reason as that one, but for a chicken (JOCKEY), alone, and each at its
// place among the draws. Who is made here is in the world at once, and not when the one it comes with is added: nobody is told
// of either before the tick is over.
//
// What is NOT here:
//   * young piglins on young hoglins, who get on by themselves (Mount, of a piglin's brain: behaviors_piglins.cpp);
//   * who comes on a ravager with a raid's wave (server/mobs/raids.cpp: Game::spawn_wave);
//   * the skeletons that a bolt of lightning leaves on their horses (SkeletonTrapGoal, a skeleton horse's:
//     server/mobs/mob_horse.cpp);
//   * a strider's, which are its class's (mob_strider.cpp, where that is);
//   * a drowned's draw of a structure's (worldgen/mobs.cpp makes both there).
#include "server/mobs/jockeys.hpp"

#include <algorithm>
#include <cmath>

#include "server/mobs/goals.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace it = proto::gen::item;

namespace {

i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

}  // namespace

// "X.create(level(), JOCKEY)", "snapTo(getX(), getY(), getZ(), getYRot(), 0.0f)" and "finalizeSpawn(level, difficulty, reason,
// null)": one more where the mob in `slot` is, turned as it is or, not `turned`, as it was made (LivingEntity's constructor:
// "setYRot(random.nextFloat() * (float) (Math.PI * 2))", of its own source: some six degrees at the most). Its slot; kNone: in
// peace nobody makes a monster, and a full table nobody at all.
u32 Game::make_beside(u32 slot, u32 type, SpawnReason reason, bool turned) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone || !can_spawn(type) || ents_.full()) return kNone;
    const u32 made =
        summon(type, ents_.x[row], ents_.y[row], ents_.z[row], turned ? ents_.yaw[row] : random_float() * 6.2831855f);
    finalize_spawn(made, nullptr, reason);
    return ents_.by_slot(made) == kNone ? kNone : made;
}

// "who.startRiding(vehicle, force, event)", by slot: either may be gone.
void Game::seat_beside(u32 slot, u32 vehicle, bool force, bool event) {
    const u32 row = ents_.by_slot(slot), on = ents_.by_slot(vehicle);
    if (row != kNone && on != kNone) start_riding(row, on, force, event);
}

// "level.getEntitiesOfClass(Chicken.class, getBoundingBox().inflate(5.0, 3.0, 5.0), ENTITY_NOT_BEING_RIDDEN)", its first: of one
// section the one that came into it first, which here is the one that has been in the world longest.
u32 Game::chicken_near(u32 row) const {
    static constexpr unsigned short kOf[] = {entity_type::kChicken};
    if (LIKELY(count_of_types(kOf) == 0)) return kNone;
    const world::Aabb area = world::inflated(box_of(row), 5.0, 3.0, 5.0);
    const double reach = static_cast<double>(push_half_width_);
    const auto section = [&](u32 of) {
        return jockeys::Section{floor_i(ents_.x[of]) >> 4, floor_i(ents_.y[of]) >> 4, floor_i(ents_.z[of]) >> 4};
    };
    u32 found = kNone;
    push_grid_.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                        push_cell_of(area.max[2] + reach), [&](u32 slot) {
                            const u32 other = ents_.by_slot(slot);
                            if (other == kNone || ents_.type[other] != entity_type::kChicken) return;
                            if (ents_.mounted(other) || !alive(other) || !world::intersects(area, box_of(other))) return;
                            if (found != kNone) {
                                const jockeys::Section a = section(other), b = section(found);
                                if (jockeys::before(b, a)) return;
                                if (!jockeys::before(a, b) && movers_[ents_.slot[found]].order < movers_[slot].order) return;
                            }
                            found = other;
                        });
    return found;
}

// Zombie.finalizeSpawn, of one that is a baby - and `may` ride ("zombieData.canSpawnJockey"): one time in twenty it gets on a
// chicken that is near, or on none if there is none; of the others one time in twenty on a chicken that comes with it.
void Game::come_on_chicken(u32 slot, bool may) {
    const jockeys::Chicken which = jockeys::chicken_of(may, [&] { return random_float(); });
    if (LIKELY(which == jockeys::Chicken::kNone)) return;
    if (which == jockeys::Chicken::kNear) {
        const u32 near = chicken_near(ents_.by_slot(slot));
        if (near == kNone) return;
        const u32 chicken = ents_.slot[near];
        set_chicken_jockey(near, true);
        seat_beside(slot, chicken);
        return;
    }
    const u32 chicken = make_beside(slot, entity_type::kChicken, SpawnReason::kOther);
    if (chicken == kNone) return;
    set_chicken_jockey(ents_.by_slot(chicken), true);
    seat_beside(slot, chicken);
}

// Spider.finalizeSpawn: "if (random.nextInt(100) == 0)" a skeleton, with a bow as any.
void Game::carry_skeleton(u32 slot, SpawnReason reason) {
    if (LIKELY(random_int(100) != 0)) return;
    if (const u32 skeleton = make_beside(slot, entity_type::kSkeleton, reason); skeleton != kNone) seat_beside(skeleton, slot);
}

// Husk.finalizeSpawn, of one that comes by itself where a camel husk has room ("triedToSpawnCamelHusk": of a group each tries,
// for the group's data is made anew with every one): one in ten has a spear in its hand and sits on a camel husk, a parched
// behind it. (The camel "setPos(getX(), getY(), getZ())": turned as it is made.)
void Game::come_on_camel_husk(u32 slot, SpawnReason reason) {
    if (!(random_float() < 0.1f)) return;
    set_mob_item(ents_.by_slot(slot), item::equip::kMainhand, ItemStack(it::kIronSpear, 1));
    const u32 camel = make_beside(slot, entity_type::kCamelHusk, reason, false);
    if (camel == kNone) return;
    seat_beside(slot, camel, true, true);  // (the one of them all that is heard of: ENTITY_MOUNT)
    if (const u32 parched = make_beside(slot, entity_type::kParched, reason); parched != kNone) seat_beside(parched, camel);
}

// ZombieHorse.finalizeSpawn, ahead of AbstractHorse's: of one that comes by itself a zombie sits on it, whatever it held a spear
// in its hand.
void Game::carry_zombie(u32 slot) {
    const u32 zombie = make_beside(slot, entity_type::kZombie, SpawnReason::kNatural);
    if (zombie == kNone) return;
    set_mob_item(ents_.by_slot(zombie), item::equip::kMainhand, ItemStack(it::kIronSpear, 1));
    seat_beside(zombie, slot);
}

// Drowned.finalizeSpawn, behind all else of it, of one that comes by itself or with a structure that is placed: with a trident
// one in two - grown, and where drowned are rare - on a zombie nautilus. (Of a structure that generates: worldgen/mobs.cpp.)
void Game::come_on_nautilus(u32 slot, SpawnReason reason) {
    const u32 row = ents_.by_slot(slot);
    const bool structure = reason == SpawnReason::kStructure;
    if ((reason != SpawnReason::kNatural && !structure) || equipment(row, item::equip::kMainhand).item() != it::kTrident) return;
    const u32 biome = biome_at(floor_i(ents_.x[row]), floor_i(ents_.y[row]), floor_i(ents_.z[row]));
    const bool many =
        biome / 64 < std::size(gen::spawning::kMoreDrowned) && (gen::spawning::kMoreDrowned[biome / 64] >> (biome % 64) & 1) != 0;
    if (!jockeys::on_nautilus(true, baby_zombie(row), many, [&] { return random_float(); })) return;
    if (const u32 nautilus = make_beside(slot, entity_type::kZombieNautilus, reason); nautilus != kNone) {
        if (structure) ents_.make_cold(ents_.by_slot(nautilus)).bits |= entity::cold::kPersistent;  // setPersistenceRequired
        seat_beside(slot, nautilus);
    }
}

// ---------------------------------------------------------------------------- a chicken that is ridden

// Chicken.setChickenJockey: it lays nothing from here on (aiStep: "!isChickenJockey() && --eggTime <= 0"), is gone where nobody
// is near (removeWhenFarAway), and is worth ten (getBaseExperienceReward). Nobody takes it back when its rider is gone.
void Game::set_chicken_jockey(u32 row, bool on) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassChicken)) return;
    ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken);
    if (c.jockey == on) return;
    const i32 left = egg_time(row);
    c.jockey = on;
    set_egg_time(row, left);
}

bool Game::chicken_jockey(u32 row) const {
    if (LIKELY(ents_.type[row] != entity_type::kChicken)) return false;
    const ai::Mind* m = mind_of(ents_.slot[row]);
    return m && own<ChickenOwn>(*m, mobs::kClassChicken).jockey;
}

// ---------------------------------------------------------------------------- one that becomes another

// ConversionType.SINGLE.convert, of who sits on whom: who sits in front on the one that is about to go sits on the new one, and
// gets on at once ("rootPassenger.stopRiding(); rootPassenger.boardingCooldown = 0; ... rootPassenger.startRiding(to)"); and what
// that one sits on the new one does ("from.stopRiding(); to.startRiding(vehicle, false, false)"). Whoever else sat on it gets
// off.
void Game::hand_over_seats(u32 from, u32 to) {
    u32 row = ents_.by_slot(from);
    if (LIKELY(!ents_.mounted(row))) return;
    if (const u32 rider = first_passenger(row); rider != kNone) {
        const entity::Handle who = ents_.handle(rider);
        stop_riding(rider);
        std::erase_if(boarding_, [&](const Boarding& b) { return b.who == who; });
        if (const u32 off = ents_.resolve(who), on = ents_.by_slot(to); off != kNone && on != kNone) start_riding(off, on);
    }
    row = ents_.by_slot(from);
    const u32 vehicle = row == kNone ? kNone : vehicle_of(row);
    if (vehicle == kNone) return;
    const u32 on = ents_.slot[vehicle];
    stop_riding(row);
    seat_beside(to, on);
}

}  // namespace server
