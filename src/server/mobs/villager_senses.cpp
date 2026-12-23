// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager notices (server/mobs/villager_brain.hpp): the sensors that nobody else has, each its class's doTick, read from
// the 26.3 jar: NearestBedSensor, VillagerHostilesSensor, VillagerBabiesSensor, SecondaryPoiSensor, GolemSensor.
#include "server/mobs/villager.hpp"

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace of_brain = proto::gen::mobs::villager_brain;

namespace {
constexpr u32 kNone = entity::kNone;
}

// NearestBedSensor, of a young one: a bed it can get to, to jump on. It is remembered when there is none any more (nobody erases
// it: who jumps on it asks whether it is a bed still). Its fields are in the state of the first JumpOnBed of the brain.
void VillagerMind::sense_bed(T& t) {
    if (!Behaviors::is_baby(t.g, t.row)) return;
    for (u32 row = 0; row < t.def->rows.size(); ++row) {
        if (t.def->rows[row].kind != mobs::kBehaviorJumpOnBed) continue;
        JumpOnBedState& s = *reinterpret_cast<JumpOnBedState*>(ai::row_state(*t.brain, *t.def, row) + sizeof(ai::RunState));
        BlockPos bed;
        if (search_beds(t, s.sensor, bed)) ai::set_pos(*t.brain, *t.def, mobs::kMemoryNearestBed, bed);
        return;
    }
}
void kSensorFnNearestBed(Game::MobTick& t) { VillagerMind::sense_bed(t); }

// NearestVisibleLivingEntitySensor, of whom it is afraid of (ACCEPTABLE_DISTANCE_FROM_HOSTILES: of each type from another
// distance on): the nearest it sees, or nobody.
void VillagerMind::sense_hostiles(T& t) {
    const u32 who = Behaviors::visible_closest(t, [&](u32 row) {
        const double far = static_cast<double>(of_brain::kFears[t.g.ents_.type[row]]);
        return far != 0.0 && distance_sqr(t.g.ents_, row, t.row) <= far * far;
    });
    if (who != kNone)
        ai::set_remembered(*t.brain, *t.def, mobs::kMemoryNearestHostile, Behaviors::remember(t.g, who));
    else
        forget(t, mobs::kMemoryNearestHostile);
}
void kSensorFnVillagerHostiles(Game::MobTick& t) { VillagerMind::sense_hostiles(t); }

// The young villagers it sees, the nearest first ("setMemory" of a list with nobody in it is "eraseMemory").
void VillagerMind::sense_babies(T& t) {
    ai::Memory* const m = memory(t, mobs::kMemoryNearestVisibleLivingEntities);
    ai::EntityList* const young = ai::list_memory(*t.brain, *t.def, mobs::kMemoryVisibleVillagerBabies, m ? m->v.list.count : 0);
    if (!young) return;
    if (m) {
        ai::EntityList& seen = m->v.list;
        for (u32 i = 0; i < seen.count; ++i) {
            const u32 row = t.g.ents_.resolve(seen.items[i]);
            if (row == kNone || !is_villager(t.g, row) || !Behaviors::is_baby(t.g, row)) continue;
            if (Behaviors::visible_at(t, seen, i, row)) young->items[young->count++] = seen.items[i];
        }
    }
    ai::commit_list(*t.brain, *t.def, mobs::kMemoryVisibleVillagerBabies);
}
void kSensorFnVillagerBabies(Game::MobTick& t) { VillagerMind::sense_babies(t); }

// SecondaryPoiSensor: the blocks its trade minds beside its workplace, four blocks about it and two up and down - a farmer's
// farmland, and of all the others nothing, who are not made to look for it.
void VillagerMind::sense_farmland(T& t) {
    Game& g = t.g;
    const std::span<const unsigned short> minds = Villagers::minds(Villagers::data(g, t.row).profession);
    if (LIKELY(minds.empty())) return forget(t, mobs::kMemorySecondaryJobSite);
    ai::Place found[9 * 5 * 9];
    u32 n = 0;
    const BlockPos me = feet(t);
    for (i32 x = -4; x <= 4; ++x)
        for (i32 y = -2; y <= 2; ++y)
            for (i32 z = -4; z <= 4; ++z) {
                const BlockPos at{java_add(me.x, x), java_add(me.y, y), java_add(me.z, z)};
                const u32 block = world::block_of(g.state_for_client(at));
                for (const unsigned short minded : minds)
                    if (minded == block) found[n++] = {{at.x, at.y, at.z}, g.dimension_};
            }
    ai::set_places(*t.brain, *t.def, mobs::kMemorySecondaryJobSite, {found, n});  // (of none: eraseMemory)
}
void kSensorFnSecondaryPois(Game::MobTick& t) { VillagerMind::sense_farmland(t); }

// GolemSensor.checkForNearbyGolem: an iron golem among everybody about it, seen or not.
void VillagerMind::sense_golem(T& t) {
    const ai::Memory* const near = memory(t, mobs::kMemoryNearestLivingEntities);
    if (!near) return;
    for (u32 i = 0; i < near->v.list.count; ++i) {
        const u32 row = t.g.ents_.resolve(near->v.list.items[i]);
        if (row == kNone || t.g.ents_.type[row] != entity_type::kIronGolem) continue;
        Villagers::golem_detected(t.g, t.row);
        return;
    }
}
void kSensorFnGolemDetected(Game::MobTick& t) { VillagerMind::sense_golem(t); }

}  // namespace server
