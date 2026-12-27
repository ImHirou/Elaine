// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager does at its work (server/mobs/villager_brain.hpp): it works at its workplace now and then - a farmer makes
// bread and compost there -, and a farmer brings in what is ripe, sows, and spreads bone meal.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows: WorkAtPoi, WorkAtComposter,
// HarvestFarmland, UseBonemeal.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "base/among.hpp"
#include "item/container.hpp"
#include "server/mobs/villager.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_FOOD_HPP
#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace of_villager = proto::gen::mobs::villager;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kFieldSpeed = 0.5f;                     // HarvestFarmland.SPEED_MODIFIER
constexpr i32 kComposterFull = 7, kComposterReady = 8;  // ComposterBlock.MAX_LEVEL, READY
constexpr u32 kEventComposterFill = 1500;               // LevelEvent.COMPOSTER_FILL
constexpr u32 kEventBonemeal = 1505;                    // LevelEvent.PARTICLES_AND_SOUND_PLANT_GROWTH
constexpr u32 kCompostable[] = {gen::item::kWheatSeeds, gen::item::kBeetrootSeeds};  // WorkAtComposter.COMPOSTABLE_ITEMS

i32 composter_level(BlockState s) { return static_cast<i32>(s - world::block_info_of(s).first_state); }

}  // namespace

// ---------------------------------------------------------------------------- WorkAtPoi, WorkAtComposter

// "target.dimension() == level.dimension() && target.pos().closerToCenterThan(body.position(), 1.73)", of its JOB_SITE.
bool VillagerMind::at_job(T& t) {
    const ai::Memory* const job = memory(t, mobs::kMemoryJobSite);
    return job && job->v.global.dimension == t.g.dimension_ && Behaviors::near_center(block_of(job->v.global), t, 1.73);
}

// checkExtraStartConditions: no sooner than fifteen seconds after it last asked, and then in one of two ticks.
bool VillagerMind::work_can_start(T& t, const Row&, void* state) {
    WorkState& s = *static_cast<WorkState*>(state);
    if (java_sub(t.env.game_time, s.last_check) < 300 || t.next_int(2) != 0) return false;
    s.last_check = t.env.game_time;
    return at_job(t);
}

// start: it is heard to work, does what its workplace is for (useWorkstation) - and has what it sells again, if it is time to.
void VillagerMind::work_start(T& t, const Row& row, void*) {
    Game& g = t.g;
    // (Of which nothing comes: no sensor and no behaviour of its brain asks for that memory, and what nobody asks for a brain
    // does not keep - Brain.registerMemory.)
    ai::set_time(*t.brain, *t.def, mobs::kMemoryLastWorkedAtPoi, t.env.game_time);
    if (const ai::Memory* const job = memory(t, mobs::kMemoryJobSite))
        Behaviors::set_look_target(t, Behaviors::block_tracker(block_of(job->v.global)));
    Villagers::play_work_sound(g, t.row);
    if (row.kind == mobs::kBehaviorWorkAtComposter) {
        use_composter(t);
        if (t.row == kNone) return;
    }
    if (Villagers::should_restock(g, t.row)) Villagers::restock(g, t.row);
}
bool VillagerMind::work_can_still_use(T& t, const Row&, void*) { return at_job(t); }
constexpr BehaviorOps kWork = {.can_start = VillagerMind::work_can_start,
                               .start = VillagerMind::work_start,
                               .can_still_use = VillagerMind::work_can_still_use,
                               .state_size = sizeof(WorkState)};
constinit const BehaviorOps kBehaviorOpsWorkAtPoi = kWork;
constinit const BehaviorOps kBehaviorOpsWorkAtComposter = kWork;

// WorkAtComposter.makeBread: three loaves at the most of three sheaves each, while it carries no more than 36. What it has no
// room for lies at its feet. (Rows move.)
void VillagerMind::bake(T& t) {
    const std::span<ItemStack> has = Villagers::inventory(t.g, t.row);
    if (item::count_of(has, gen::item::kBread) > 36) return;
    const u32 loaves = static_cast<u32>(std::min(3, item::count_of(has, gen::item::kWheat) / 3));
    if (loaves == 0) return;
    item::remove_type(has, gen::item::kWheat, loaves * 3);
    ItemStack left = item::add_to(has, ItemStack(gen::item::kBread, loaves));
    if (left.empty()) return;
    // Entity.spawnAtLocation(level, stack, 0.5f)
    t.g.spawn_item(std::move(left), t.self.x, t.self.y + 0.5, t.self.z, 10);
    t.row = t.g.ents_.by_slot(t.slot);
}

// WorkAtComposter.useWorkstation, compostItems: twenty seeds at the most, of those it has more than ten of a kind of - counted
// from the last of its stacks -, until it is full. A ready one is emptied first. (Rows move.)
void VillagerMind::use_composter(T& t) {
    Game& g = t.g;
    const ai::Memory* const job = memory(t, mobs::kMemoryJobSite);
    if (!job) return;
    const BlockPos at = block_of(job->v.global);
    BlockState state = g.state_for_client(at);
    if (world::block_info_of(state).kind != block_kind::kComposter) return;
    bake(t);
    if (t.row == kNone) return;
    if (composter_level(state) == kComposterReady) {
        state = g.take_compost(state, at, t.row);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
    }
    i32 left = 20, seen[std::size(kCompostable)] = {};
    BlockState now = state;
    for (i32 i = static_cast<i32>(Merchant::kInventory) - 1; i >= 0 && left > 0 && composter_level(now) != kComposterFull; --i) {
        const ItemStack& stack = Villagers::inventory(g, t.row)[static_cast<u32>(i)];
        const auto* const kind = std::find(std::begin(kCompostable), std::end(kCompostable), stack.empty() ? 0u : stack.item());
        if (kind == std::end(kCompostable)) continue;
        const i32 count = static_cast<i32>(stack.count());
        i32& of_it = seen[kind - kCompostable];
        of_it += count;
        const i32 use = std::min({of_it - 10, left, count});
        if (use <= 0) continue;
        left -= use;
        for (i32 j = 0; j < use && composter_level(now) != kComposterFull; ++j) {  // ComposterBlock.insertItem
            // (Of a stack that is none its patch says so of: "compostable != null", and nothing is taken.)
            const ItemStack& one = Villagers::inventory(g, t.row)[static_cast<u32>(i)];
            if (UNLIKELY(!item::compostable(one))) break;
            now = g.compost(now, at, g.compost_layers(one, now, at), t.row);
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            Villagers::inventory(g, t.row)[static_cast<u32>(i)].shrink(1);
        }
    }
    g.level_event(kEventComposterFill, at, now != state ? 1 : 0);  // spawnComposterFillEffects
}

// ---------------------------------------------------------------------------- HarvestFarmland

bool VillagerMind::grown_crop(BlockState s) {  // "block instanceof CropBlock && isMaxAge(state)"
    const BlockInfo& info = world::block_info_of(s);
    return info.kind == block_kind::kCrop && static_cast<u32>(s - info.first_state) >= (info.alt[1] & 0xFFu);
}
bool VillagerMind::growing_crop(BlockState s) {
    const BlockInfo& info = world::block_info_of(s);
    return info.kind == block_kind::kCrop && static_cast<u32>(s - info.first_state) < (info.alt[1] & 0xFFu);
}
bool VillagerMind::harvestable(T& t, BlockPos at) {  // validPos: a crop that is ripe, or nothing over farmland
    const BlockState s = t.g.state_for_client(at);
    return grown_crop(s) ||
           (world::is_air(s) &&
            world::block_info_of(t.g.state_for_client({at.x, java_sub(at.y, 1), at.z})).kind == block_kind::kFarmland);
}
void VillagerMind::pick_farmland(T& t, HarvestState& s) {  // getValidFarmland: one of them, drawn
    s.has_at = s.count != 0;
    if (s.has_at) s.at = s.all[t.next_int(s.count)];
}
void VillagerMind::to_farmland(T& t, const HarvestState& s) {
    Behaviors::walk_and_look_at(t, Behaviors::block_tracker(s.at), kFieldSpeed, 1);
}

// checkExtraStartConditions, of a farmer, while the game rule mob_griefing holds: what there is to do in the 27 blocks about it.
bool VillagerMind::harvest_can_start(T& t, const Row&, void* state) {
    HarvestState& s = *static_cast<HarvestState*>(state);
    Game& g = t.g;
    if (!g.mob_griefing_ || Villagers::data(g, t.row).profession != gen::villager_profession::kFarmer) return false;
    s.count = 0;
    for (i32 x = -1; x <= 1; ++x)
        for (i32 y = -1; y <= 1; ++y)
            for (i32 z = -1; z <= 1; ++z) {
                const BlockPos at{floor_int(t.self.x + x), floor_int(t.self.y + y), floor_int(t.self.z + z)};
                if (harvestable(t, at)) s.all[s.count++] = at;
            }
    pick_farmland(t, s);
    return s.has_at;
}
void VillagerMind::harvest_start(T& t, const Row&, void* state) {
    const HarvestState& s = *static_cast<HarvestState*>(state);
    if (t.env.game_time > s.next_ok && s.has_at) to_farmland(t, s);
}
bool VillagerMind::harvest_can_still_use(T&, const Row&, void* state) {
    return static_cast<HarvestState*>(state)->worked < 200;  // HARVEST_DURATION
}
void VillagerMind::harvest_stop(T& t, const Row&, void* state) {
    HarvestState& s = *static_cast<HarvestState*>(state);
    forget(t, mobs::kMemoryLookTarget);
    forget(t, mobs::kMemoryWalkTarget);
    s.worked = 0;
    s.next_ok = t.env.game_time + 40;
}

// tick, within a block of the one it is about: what is ripe is broken; where nothing stands it sows the first seed it carries, a
// tick later; and once something grows there it goes to the next.
void VillagerMind::harvest_tick(T& t, const Row&, void* state) {
    HarvestState& s = *static_cast<HarvestState*>(state);
    Game& g = t.g;
    if (s.has_at && !Behaviors::near_center(s.at, t, 1.0)) return;
    ++s.worked;
    if (!s.has_at || t.env.game_time <= s.next_ok) return;
    const BlockState was = g.state_for_client(s.at);  // (as it was before any of this: the next step is the next tick's)
    if (grown_crop(was)) {
        g.break_block(s.at, true, Game::kUpdateLimit, t.row);
        t.row = g.ents_.by_slot(t.slot);
        return;
    }
    if (world::is_air(was)) {
        if (world::block_info_of(g.state_for_client({s.at.x, java_sub(s.at.y, 1), s.at.z})).kind != block_kind::kFarmland) return;
        for (u32 i = 0; i < Merchant::kInventory; ++i) {
            const ItemStack& seed = Villagers::inventory(g, t.row)[i];
            if (seed.empty() || !base::among(of_villager::kPlantableSeeds, seed.item())) continue;
            const u32 block = seed.info().block;
            if (block == gen::kNoBlock) continue;  // "itemStack.getItem() instanceof BlockItem"
            const BlockState place = static_cast<BlockState>(world::block_info(block).default_state);
            g.set_block(s.at, place);
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            g.game_event(gen::game_event::kBlockPlace, s.at, t.row, place);
            g.play_sound(gen::sound::kItemCropPlant, cb::Sound::kSourceBlocks, s.at.x, s.at.y, s.at.z, 1.0f, 1.0f);
            Villagers::inventory(g, t.row)[i].shrink(1);
            break;
        }
        return;
    }
    if (!growing_crop(was)) return;
    if (BlockPos *const end = s.all + s.count, *const at = std::find(s.all, end, s.at); at != end) {  // List.remove
        std::move(at + 1, end, at);
        --s.count;
    }
    pick_farmland(t, s);
    if (!s.has_at) return;
    s.next_ok = t.env.game_time + 20;
    to_farmland(t, s);
}
constinit const BehaviorOps kBehaviorOpsHarvestFarmland = {.can_start = VillagerMind::harvest_can_start,
                                                           .start = VillagerMind::harvest_start,
                                                           .can_still_use = VillagerMind::harvest_can_still_use,
                                                           .tick = VillagerMind::harvest_tick,
                                                           .stop = VillagerMind::harvest_stop,
                                                           .state_size = sizeof(HarvestState)};

// ---------------------------------------------------------------------------- UseBonemeal

// pickNextTarget: of the crops about it that still grow one, each as likely ("random.nextInt(++count) == 0").
void VillagerMind::pick_crop(T& t, BonemealState& s) {
    const BlockPos me = feet(t);
    s.has_at = false;
    u32 count = 0;
    for (i32 x = -1; x <= 1; ++x)
        for (i32 y = -1; y <= 1; ++y)
            for (i32 z = -1; z <= 1; ++z) {
                const BlockPos at{java_add(me.x, x), java_add(me.y, y), java_add(me.z, z)};
                if (growing_crop(t.g.state_for_client(at)) && t.next_int(++count) == 0) s.at = at, s.has_at = true;
            }
}
void VillagerMind::to_crop(T& t, const BonemealState& s) {  // setCurrentCropAsTarget
    if (s.has_at) Behaviors::walk_and_look_at(t, Behaviors::block_tracker(s.at), kFieldSpeed, 1);
}

// checkExtraStartConditions: on every tenth of its ticks, eight seconds after it last did - and while it has bone meal.
bool VillagerMind::bonemeal_can_start(T& t, const Row&, void* state) {
    BonemealState& s = *static_cast<BonemealState*>(state);
    const i64 ticks = static_cast<i32>(t.g.tick_count_in_turn(t.slot));  // tickCount: an int
    if (ticks % 10 != 0 || (s.last_session != 0 && s.last_session + 160 > ticks)) return false;
    if (item::count_of(Villagers::inventory(t.g, t.row), gen::item::kBoneMeal) <= 0) return false;
    pick_crop(t, s);
    return s.has_at;
}
void VillagerMind::bonemeal_start(T& t, const Row&, void* state) {
    BonemealState& s = *static_cast<BonemealState*>(state);
    to_crop(t, s);
    t.g.equip_in_world(t.row, item::equip::kMainhand, ItemStack(gen::item::kBoneMeal, 1));
    s.next_cycle = t.env.game_time;
    s.worked = 0;
}
bool VillagerMind::bonemeal_can_still_use(T&, const Row&, void* state) {
    const BonemealState& s = *static_cast<BonemealState*>(state);
    return s.worked < 80 && s.has_at;  // BONEMEALING_DURATION
}
void VillagerMind::bonemeal_tick(T& t, const Row&, void* state) {
    BonemealState& s = *static_cast<BonemealState*>(state);
    Game& g = t.g;
    if (t.env.game_time < s.next_cycle || !Behaviors::near_center(s.at, t, 1.0)) return;
    ++s.worked;
    const auto has = Villagers::inventory(g, t.row);
    const auto meal =
        std::ranges::find_if(has, [](const ItemStack& i) { return !i.empty() && i.item() == gen::item::kBoneMeal; });
    if (meal == has.end()) return;
    const u32 i = static_cast<u32>(meal - has.begin());
    const bool grew = g.grow_crop(s.at);  // BoneMealItem.growCrop
    if ((t.row = g.ents_.by_slot(t.slot)) == kNone || !grew) return;
    Villagers::inventory(g, t.row)[i].shrink(1);
    g.level_event(kEventBonemeal, s.at, 15);
    pick_crop(t, s);
    to_crop(t, s);
    s.next_cycle = t.env.game_time + 40;
}
void VillagerMind::bonemeal_stop(T& t, const Row&, void* state) {
    t.g.equip_in_world(t.row, item::equip::kMainhand, ItemStack());
    static_cast<BonemealState*>(state)->last_session = t.g.tick_count(t.row);
}
constinit const BehaviorOps kBehaviorOpsUseBonemeal = {.can_start = VillagerMind::bonemeal_can_start,
                                                       .start = VillagerMind::bonemeal_start,
                                                       .can_still_use = VillagerMind::bonemeal_can_still_use,
                                                       .tick = VillagerMind::bonemeal_tick,
                                                       .stop = VillagerMind::bonemeal_stop,
                                                       .state_size = sizeof(BonemealState)};

}  // namespace server
