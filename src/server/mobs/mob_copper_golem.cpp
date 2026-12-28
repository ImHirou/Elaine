// SPDX-License-Identifier: GPL-3.0-or-later
// The copper golem (net.minecraft.world.entity.animal.golem.CopperGolem, CopperGolemAi, 26.3): a mob with a Brain that takes
// what is in copper chests, sixteen at a time, and puts it where there is some of it already. Its brain's rows are generated
// (tools/mcgen/mobs/copper_golem.py) and most of their kinds are every brain's (behaviors_core.cpp, behaviors_shared.cpp); what
// is its class's own is here, each function named for the method it follows:
//   TransportItemsBetweenContainers   whom it goes to, how it waits for its turn, stands there, takes and gives
//   CopperGolemAi (onReachedTargetInteraction, onTravelling, shouldQueueForTarget)   the lid, what it shows, what is heard
//   CopperGolem.hasContainerOpen      ...and that a chest counts it among those who have it open (Game::chest_users)
//   CopperGolem.updateWeathering, canTurnToStatue, turnToStatue   it goes green with the world's time, and stands still at last
//   CopperGolem.mobInteract, thunderHit   what it holds into a hand, shears, wax, an axe; a bolt, which cleans it
//   its constructor, finalizeSpawn, actuallyHurt, dropEquipment, getHurtSound, getDeathSound, its tag
// Elsewhere: how one is built, and the chest it leaves (server/blocks/golems.cpp), the statue and the golem that an axe frees
// (server/blocks/statues.cpp), its flower and the shears that take it (shearing.cpp), who gives it one (mob_iron_golem.cpp),
// what its steps sound like (entities/steps.cpp).
//
// What is NOT here:
//   * the turning of its head and its sound (setupAnimationStates, playHeadSpinSound): a client's;
//   * which of several chests that are just as near it goes to: vanilla takes the first a chunk's map of block entities comes to.
// ...and what is otherwise on purpose (Slots, container):
//   * a chest whose loot has a map in it that is still being drawn has nothing for it yet - vanilla draws it there and then;
//   * half of a double chest that is broken while it stands there is no container any more: what it has for that half stays in
//     its hand. Vanilla's is one that is empty, and what is put into it is gone.
#include "server/mobs/class_hooks.hpp"

#include <algorithm>
#include <cstdlib>

#include "ai/navigation.hpp"
#include "base/among.hpp"
#include "item/food.hpp"
#include "nbt/nbt.hpp"
#include "server/mobs/transport.hpp"
#include "server/save/tag_values.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace be_type = proto::gen::block_entity_type;
namespace ed = proto::gen::entity_data;
namespace eq = item::equip;
namespace it = proto::gen::item;
namespace tables = proto::gen::mobs::copper_golem;

namespace {

constexpr u32 kNone = entity::kNone;

enum Weather : u32 { kUnaffected, kExposed, kWeathered, kOxidized };  // WeatheringCopper.WeatherState
constexpr std::string_view kWeatherNames[] = {"unaffected", "exposed", "weathered", "oxidized"};
enum State : u32 { kIdle, kGettingItem, kGettingNoItem, kDroppingItem, kDroppingNoItem };  // CopperGolemState
constexpr i32 kWeatheringFrom = 504000, kWeatheringTo = 552000;                            // WEATHERING_TICK_FROM, _TO
constexpr float kTurnToStatue = 0.0058f;                                                   // TURN_TO_STATUE_CHANCE
constexpr double kInteractionRange = 3.0;                                                  // getContainerInteractionRange
constexpr float kGuaranteedDrop = 2.0f;                                                    // Mob.setGuaranteedDrop
constexpr u32 kWaxOn = 3003, kWaxOff = 3004, kScrape = 3005;                               // LevelEvent.PARTICLES_...

// TransportItemsBetweenContainers' constants
constexpr i32 kInteractionTime = 60;   // TARGET_INTERACTION_TIME
constexpr i64 kVisitedFor = 6000;      // VISITED_POSITIONS_MEMORY_TIME
constexpr u32 kMostVisited = 10;       // MAX_VISITED_POSITIONS
constexpr u32 kMostUnreachable = 50;   // MAX_UNREACHABLE_POSITIONS
constexpr i32 kIdleCooldown = 140;     // IDLE_COOLDOWN
constexpr i32 kLidUp = 1, kSound = 9;  // CopperGolemAi.TICK_TO_START_ON_REACHED_INTERACTION, TICK_TO_PLAY_ON_REACHED_SOUND

struct Transport {                                                                    // TransportItemsBetweenContainers
    enum Step : u8 { kTravelling, kQueuing, kInteracting };                           // TransportItemState
    enum What : u8 { kNothing, kPickUp, kPickUpNothing, kPutDown, kPutDownNothing };  // ContainerInteractionState, or null
    u8 step;                                                                          // state
    u8 what;                                                                          // interactionState
    bool has_target;                                                                  // target != null...
    bool pair;               // ...whose container is both halves of a double chest
    BlockState state;        // target.state: the block as it was when it was chosen
    i32 ticks;               // ticksSinceReachingTarget
    BlockPos pos, other;     // target.pos, and the other half's if `pair`
    u32 chest, other_chest;  // target.blockEntity, and the other half's: entries of Game::chests_
};

double square(double v) { return v * v; }

}  // namespace

struct CopperGolem;
template <>
struct ClassCode<CopperGolem> {
    using Row = mobs::BehaviorRow;
    using T = Game::MobTick;

    static CopperGolemOwn& own_of(ai::Mind& m) { return own<CopperGolemOwn>(m, mobs::kClassCopperGolem); }
    static u32 weather(const Game& g, u32 row) {
        return static_cast<u32>(g.ents_.shown(row, ed::copper_golem::kWeatherState)) & 3u;
    }
    static void set_weather(Game& g, u32 row, u32 to) { g.ents_.set_shown(row, ed::copper_golem::kWeatherState, to); }
    static void set_state(Game& g, u32 row, State to) { g.ents_.set_shown(row, ed::copper_golem::kCopperGolemState, to); }

    // ---------------------------------------------------------------------------- the chest it stands at

    // setOpenedChestPos, clearOpenedChestPos
    static void set_opened(Game& g, T& t, BlockPos pos) {
        CopperGolemOwn& o = own_of(t.mind);
        if (!o.has_opened) g.chest_golems_.push_back(g.ents_.handle(t.row));
        o.opened = pos, o.has_opened = true;
    }
    static void clear_opened(Game& g, T& t) {
        CopperGolemOwn& o = own_of(t.mind);
        if (LIKELY(!o.has_opened)) return;
        o.has_opened = false;
        std::erase(g.chest_golems_, g.ents_.handle(t.row));
    }

    // CopperGolem.hasContainerOpen(counter, pos): it stands at that chest, or at the other half of it as that is now.
    static bool has_open(const Game& g, BlockPos opened, BlockPos pos) {
        if (opened == pos) return true;
        const BlockState state = g.world_.block(opened.x, opened.y, opened.z);
        BlockPos other;
        return world::block_info_of(state).kind == gen::block_kind::kChest && g.chest_other_half(state, opened, other) &&
               other == pos;
    }

    // ---------------------------------------------------------------------------- TransportItemsBetweenContainers

    static bool picking_up(const T& t) { return t.g.equipment(t.row, eq::kMainhand).empty(); }  // isPickingUpItems
    static bool wanted(const T& t, BlockState state) {                                          // isWantedBlock
        const unsigned short block = static_cast<unsigned short>(world::block_of(state));
        return picking_up(t) ? base::among(tables::kSource, block) : base::among(tables::kDestination, block);
    }

    // TransportItemTarget.tryCreatePossibleTarget(blockEntity, level), of a chest: with its other half, where it is one of a pair
    // (ChestBlock.getContainer(.., false): DoubleBlockCombiner.combineWithNeigbour). False: no chest stands there that this
    // server can look into, or one of the two is kept shut.
    static bool take(const Game& g, BlockPos pos, Transport& s) { return take(g, pos, g.world_.block(pos.x, pos.y, pos.z), s); }
    static bool take(const Game& g, BlockPos pos, BlockState state, Transport& s) {
        const world::BlockEntityRef* ref = g.world_.block_entity(pos.x, pos.y, pos.z);
        const world::BlockInfo& info = world::block_info_of(state);
        if (!ref || (ref->data & Game::kOpaqueBlockEntity) || info.kind != gen::block_kind::kChest || g.chest_blocked(pos))
            return false;
        s.pos = pos, s.state = state, s.chest = ref->data, s.pair = false;
        BlockPos other;
        if (!g.chest_other_half(state, pos, other)) return true;
        const BlockState beside = g.world_.block(other.x, other.y, other.z);
        // "neighbourState.is(state.getBlock()) && neighbourType != SINGLE && type != neighbourType && its FACING is the same":
        // which is that the half over there has this one for its own.
        BlockPos back;
        if (world::block_of(beside) != world::block_of(state) || !g.chest_other_half(beside, other, back) || !(back == pos) ||
            (beside - info.first_state) / gen::props::chest::kFacingStride !=
                (state - info.first_state) / gen::props::chest::kFacingStride)
            return true;
        if (g.chest_blocked(other)) return false;
        const world::BlockEntityRef* second = g.world_.block_entity(other.x, other.y, other.z);
        if (!second) return true;
        if (second->data & Game::kOpaqueBlockEntity) return false;
        s.pair = true, s.other = other, s.other_chest = second->data;
        return true;
    }

    // TransportItemTarget.getBlockEntityContainer(level): what is there now, by the state it was chosen with - its other half may
    // be gone, or have come. False: null, no container.
    static bool look_again(const Game& g, Transport& s) {
        Transport now{};
        if (!take(g, s.pos, s.state, now)) return false;
        s.chest = now.chest, s.pair = now.pair, s.other = now.other, s.other_chest = now.other_chest;
        return true;
    }

    // getConnectedTargets(target, level), without the target itself: the other half, by the state the target was chosen with.
    static bool connected(const Game& g, const Transport& s, Transport& out) {
        BlockPos other;
        return g.chest_other_half(s.state, s.pos, other) && take(g, other, out);
    }

    // isAnotherMobInteractingWithTarget: "getConnectedTargets(target, level).anyMatch(shouldQueueForTarget)" - somebody has it
    // open. (Nobody has one whose count is nought - whoever opens one counts there first -, and then nobody is looked for.)
    static bool in_use(T& t, const Transport& s) {
        const auto by_somebody = [&](BlockPos pos, u32 chest) {
            return t.g.chests_[chest].open != 0 && t.g.chest_users(pos, chest) != 0;
        };
        Transport half;
        return by_somebody(s.pos, s.chest) || (connected(t.g, s, half) && by_somebody(half.pos, half.chest));
    }

    // The container of the target, as a hopper would see it: its halves, the right one first. (Behind look_again.)
    static ContainerView container(const Transport& s) {
        ContainerView c;
        const auto half = [&](BlockPos pos, u32 chest) {
            c.chest[c.count] = chest, c.pos[c.count] = pos;
            ++c.count;
        };
        c.kind = gen::block_kind::kChest, c.size = Chest::kSlots;
        if (s.pair && !right_half(s)) half(s.other, s.other_chest);
        half(s.pos, s.chest);
        if (s.pair && right_half(s)) half(s.other, s.other_chest);
        return c;
    }
    // Its slots (transport.hpp): what a half has a loot table for is there from the first of its slots that somebody asks for
    // (RandomizableContainerBlockEntity.unpackLootTable) - null, while a map in it is still being drawn.
    struct Slots {
        Game& g;
        const ContainerView& c;
        bool there[2] = {false, false};
        item::ItemStack* operator()(u32 i) {
            const u32 half = i / c.size, chest = c.chest[half];
            if (!there[half] && g.has_loot_table(chest) && !g.unpack_loot(chest)) return nullptr;
            there[half] = true;
            return &g.chests_[chest].items[i % c.size];
        }
        u32 count() const { return c.count * c.size; }
    };
    static bool right_half(const Transport& s) {
        constexpr u32 kRight = 2;  // ChestType
        return (s.state - world::block_info_of(s.state).first_state) / gen::props::chest::kTypeStride % 3 == kRight;
    }

    // getInteractionRange: "hasFinishedPath(body) ? 1.0 : 0.5"
    static double interaction_range(const T& t) {
        const ai::Path* path = t.way().nav.path;
        return path && path->done() ? 1.0 : 0.5;
    }

    // setMiddleYPosition(body, pos)
    static world::Aabb box_of(const T& t) { return world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height); }
    static void middle(const T& t, double (&at)[3]) {
        const world::Aabb box = box_of(t);
        at[1] = at[1] + (box.max[1] - box.min[1]) / 2.0;
    }

    // isWithinTargetDistance(distance, target, level, body, fromPos): the chest's box, as much wider and half a block higher and
    // lower, meets the golem's if the middle of that is there.
    static bool within(const T& t, const Transport& s, double distance, const double (&from)[3]) {
        const world::Aabb body = box_of(t);
        world::Aabb there{};
        for (u32 i = 0; i < 3; ++i) {  // AABB.ofSize
            const double half = (body.max[i] - body.min[i]) / 2.0;
            there.min[i] = from[i] - half, there.max[i] = from[i] + half;
        }
        world::NowBoxes own;
        const std::span<const world::Box> shape = world::collision_boxes_now(t.g.world_, s.state, s.pos.x, s.pos.y, s.pos.z, own);
        if (shape.empty()) return false;  // (a chest has one: "VoxelShape.bounds" of none throws)
        world::Aabb chest{{1e9, 1e9, 1e9}, {-1e9, -1e9, -1e9}};
        for (const world::Box& b : shape)
            for (u32 i = 0; i < 3; ++i)
                chest.min[i] = std::min(chest.min[i], static_cast<double>(b.min[i])),
                chest.max[i] = std::max(chest.max[i], static_cast<double>(b.max[i]));
        const double grown[3] = {distance, 0.5, distance};
        const i32 at[3] = {s.pos.x, s.pos.y, s.pos.z};
        for (u32 i = 0; i < 3; ++i)
            chest.min[i] = chest.min[i] - grown[i] + static_cast<double>(at[i]),
            chest.max[i] = chest.max[i] + grown[i] + static_cast<double>(at[i]);
        return world::intersects(chest, there);
    }
    static bool within(const T& t, const Transport& s, double distance) {  // ...of where it stands: getCenterPos
        double at[3] = {t.self.x, t.self.y, t.self.z};
        middle(t, at);
        return within(t, s, distance, at);
    }

    // canSeeAnyTargetSide: a line from there to the middle of one of its block's six sides meets nothing before the chest
    static bool sees_a_side(const T& t, const Transport& s, const double (&from)[3]) {
        const double centre[3] = {static_cast<double>(s.pos.x) + 0.5, static_cast<double>(s.pos.y) + 0.5,
                                  static_cast<double>(s.pos.z) + 0.5};
        for (u32 side = 0; side < 6; ++side) {
            const double to[3] = {centre[0] + 0.5 * static_cast<double>(world::kStepX[side]),
                                  centre[1] + 0.5 * static_cast<double>(world::kStepY[side]),
                                  centre[2] + 0.5 * static_cast<double>(world::kStepZ[side])};
            const world::ClipHit hit = world::clip(t.g.world_, from, to, world::ClipBlock::kCollider, world::ClipFluid::kNone);
            if (hit.hit && hit.x == s.pos.x && hit.y == s.pos.y && hit.z == s.pos.z) return true;
        }
        return false;
    }

    // hasValidTravellingPath: where the path it is on ends - or the one it would be, while it has none -, it can reach the chest
    // from there, and sees it. With no path at all it is let try, from anywhere but beside the chest.
    static bool has_way(T& t, const Transport& s) {
        ai::Path* const own_path = t.way().nav.path;
        ai::Path* path = own_path ? own_path : ai::nav_create_path(t.way(), t.goer(), t.env, s.pos, 0);
        double from[3] = {t.self.x, t.self.y, t.self.z};  // getPositionToReachTargetFrom
        const bool none = path == nullptr;
        if (path && path->count != 0) {
            const ai::PathNode& end = path->nodes()[path->count - 1];
            from[0] = static_cast<double>(end.x) + 0.5, from[1] = static_cast<double>(end.y),
            from[2] = static_cast<double>(end.z) + 0.5;
        }
        if (path && path != own_path) t.env.pool.drop(path);
        middle(t, from);
        const bool reaches = within(t, s, interaction_range(t), from);
        return (none && !reaches) || (reaches && sees_a_side(t, s, from));
    }

    static bool lists(std::span<const ai::Place> places, u32 dimension, BlockPos pos) {
        for (const ai::Place& p : places)
            if (p.dimension == dimension && p.pos[0] == pos.x && p.pos[1] == pos.y && p.pos[2] == pos.z) return true;
        return false;
    }

    // isPositionAlreadyVisited: it, or its other half, is one it has been to or could not get to
    static bool visited(const T& t, const Transport& s) {
        const std::span<const ai::Place> been = ai::places_of(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions);
        const std::span<const ai::Place> barred =
            ai::places_of(*t.brain, *t.def, mobs::kMemoryUnreachableTransportBlockPositions);
        if (been.empty() && barred.empty()) return false;
        const u32 here = t.g.dimension_;
        if (lists(been, here, s.pos) || lists(barred, here, s.pos)) return true;
        Transport half;
        return connected(t.g, s, half) && (lists(been, here, half.pos) || lists(barred, here, half.pos));
    }

    // getTransportTarget: of the chests in the chunks about it the nearest - to where it stands - that is of the kind it wants
    // now, in its area ("new AABB(blockPosition()).inflate(32, 8, 32)"; of one that rides, a block about it), not visited, no
    // lid kept shut and no lock.
    static bool find_target(const T& t, const Row& row, Transport& s) {
        const Game& g = t.g;
        const bool rides = g.is_passenger(t.row);
        const i32 wide = rides ? 1 : row.n[0], high = rides ? 1 : row.n[1];
        const BlockPos at = block_position(g.ents_, t.row);
        const i32 cx = at.x >> 4, cz = at.z >> 4, about = (wide >> 4) + 1;
        double closest = 3.4028234663852886E38;
        bool found = false;
        for (i32 z = cz - about; z <= cz + about; ++z)  // ChunkPos.rangeClosed
            for (i32 x = cx - about; x <= cx + about; ++x) {
                const world::Chunk* const chunk = g.world_.find(x, z);  // getChunkNow
                if (!chunk) continue;
                for (u32 i = 0; i < chunk->block_entity_count; ++i) {
                    const world::BlockEntityRef& ref = chunk->block_entities[i];
                    if (ref.type != be_type::kChest && ref.type != be_type::kTrappedChest)
                        continue;  // "instanceof ChestBlockEntity"
                    const BlockPos pos{x * 16 + (ref.xz >> 4), ref.y, z * 16 + (ref.xz & 15)};
                    const double distance = square(static_cast<double>(pos.x) + 0.5 - t.self.x) +
                                            square(static_cast<double>(pos.y) + 0.5 - t.self.y) +
                                            square(static_cast<double>(pos.z) + 0.5 - t.self.z);
                    if (distance >= closest || pos.x < at.x - wide || pos.x > at.x + wide || pos.y < at.y - high ||
                        pos.y > at.y + high || pos.z < at.z - wide || pos.z > at.z + wide)
                        continue;
                    if (!wanted(t, g.world_.block(pos.x, pos.y, pos.z))) continue;
                    Transport one{};
                    if (!take(g, pos, one) || visited(t, one) || g.has_lock(g.chests_[one.chest].keep)) continue;
                    s.pos = one.pos, s.state = one.state, s.chest = one.chest;
                    s.pair = one.pair, s.other = one.other, s.other_chest = one.other_chest;
                    closest = distance;
                    found = true;
                }
            }
        return found;
    }

    // stopTargetingCurrentTarget
    static void let_go(T& t, Transport& s) {
        s.ticks = 0;
        s.has_target = false;
        ai::nav_stop(t.way().nav, t.env.pool);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    }
    // clearMemoriesAfterMatchingTargetFound
    static void begin_anew(T& t, Transport& s) {
        let_go(t, s);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryUnreachableTransportBlockPositions);
    }
    // enterCooldownAfterNoMatchingTargetFound
    static void rest_a_while(T& t, Transport& s) {
        begin_anew(t, s);
        if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, mobs::kMemoryTransportItemsCooldownTicks))
            m->v.number = kIdleCooldown;
    }

    // What a set of places is with `pos` in it: how many, and `out` - which has room for the most and one more -; more than
    // that, and only that it is too many is said.
    static u32 with_place(std::span<const ai::Place> places, u32 dimension, BlockPos pos, std::span<ai::Place> out) {
        const u32 n = static_cast<u32>(places.size()) + (lists(places, dimension, pos) ? 0 : 1);
        if (n >= out.size()) return n;
        std::copy(places.begin(), places.end(), out.begin());
        if (n > places.size()) out[n - 1] = {{pos.x, pos.y, pos.z}, dimension};
        return n;
    }

    // setVisitedBlockPos: remembered for five minutes. With the eleventh it has been to enough of them in vain.
    static void remember_visit(T& t, Transport& s) {
        ai::Place all[kMostVisited + 1];
        const u32 n = with_place(ai::places_of(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions), t.g.dimension_, s.pos, all);
        if (n > kMostVisited) return rest_a_while(t, s);
        ai::set_places(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions, {all, n}, kVisitedFor);
    }

    // markVisitedBlockPosAsUnreachable
    static void remember_no_way(T& t, Transport& s) {
        ai::Place all[kMostUnreachable + 1];
        const u32 n = with_place(ai::places_of(*t.brain, *t.def, mobs::kMemoryUnreachableTransportBlockPositions), t.g.dimension_,
                                 s.pos, all);
        if (n > kMostUnreachable) return rest_a_while(t, s);
        ai::Place been[ai::kPlacesOfTag];
        u32 left = 0;
        for (const ai::Place& p : ai::places_of(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions))
            if (left < std::size(been) && !lists({&p, 1}, t.g.dimension_, s.pos)) been[left++] = p;
        ai::set_places(*t.brain, *t.def, mobs::kMemoryVisitedBlockPositions, {been, left}, kVisitedFor);
        ai::set_places(*t.brain, *t.def, mobs::kMemoryUnreachableTransportBlockPositions, {all, n}, kVisitedFor);
    }

    // onStartTravelling, and the golem's own (CopperGolemAi.onTravelling)
    static void set_out(T& t, Transport& s) {
        clear_opened(t.g, t);
        set_state(t.g, t.row, kIdle);
        s.step = Transport::kTravelling;
        s.what = Transport::kNothing;
        s.ticks = 0;
    }

    // hasValidTarget. (What it holds decides what it wants: a golem whose hand was emptied turns round.)
    static bool target_stands(T& t, Transport& s) {
        if (!s.has_target || !wanted(t, s.state)) return false;
        const world::BlockEntityRef* ref = t.g.world_.block_entity(s.pos.x, s.pos.y, s.pos.z);
        if (!ref || ref->data != s.chest || t.g.chest_blocked(s.pos)) return false;
        if (s.step != Transport::kTravelling || has_way(t, s)) return true;
        remember_no_way(t, s);
        return false;
    }

    // updateInvalidTarget. True: it has another target now, or none.
    static bool renew_target(T& t, const Row& row, Transport& s) {
        if (target_stands(t, s)) return false;
        let_go(t, s);
        if (!find_target(t, row, s)) {
            rest_a_while(t, s);
            return true;
        }
        s.has_target = true;
        set_out(t, s);
        remember_visit(t, s);
        return true;
    }

    // stopInPlace
    static void stand_still(T& t) {
        ai::nav_stop(t.way().nav, t.env.pool);
        phys::Steer& steer = t.mind.steer;
        steer.xxa = 0.0f, steer.yya = 0.0f, steer.zza = 0.0f, steer.speed = 0.0f;  // setXxa, setYya, setSpeed
        t.g.ents_.vx[t.row] = 0.0, t.g.ents_.vz[t.row] = 0.0;
    }

    static void walk_to(T& t, const Row& row, const Transport& s) {  // walkTowardsTarget
        Behaviors::walk_and_look_at(t, Behaviors::block_tracker(s.pos), row.f[0], 0);
    }

    // doReachedTargetInteraction: what it can do there - "isPickingUpItems(body)": is there anything in it; else, is it empty, or
    // is there an item like the one in its hand
    static u8 what_there(T& t, Slots& at) {
        const item::ItemStack& held = t.g.equipment(t.row, eq::kMainhand);
        if (held.empty()) return transport::has_any(at.count(), at) ? Transport::kPickUp : Transport::kPickUpNothing;
        return transport::takes(at.count(), at, held) ? Transport::kPutDown : Transport::kPutDownNothing;
    }

    // CopperGolemAi.onReachedTargetInteraction(state, sound): the lid goes up for it, and it shows what it is at; it is heard;
    // and at the end the lid goes down. (Of a double chest it does not: CompoundContainer says that nobody has it open, whoever
    // has. Its two lids find out by themselves, with the count they make every five ticks.) Of a chest that is no container by
    // then - its other half is kept shut - nothing.
    static void at_chest(T& t, Transport& s) {
        if (s.ticks != kLidUp && s.ticks != kSound && s.ticks != kInteractionTime) return;
        if (!look_again(t.g, s)) return;
        struct Shown {
            State state;
            u32 sound;
        };
        static constexpr Shown kShown[] = {
            {kIdle, 0},
            {kGettingItem, gen::sound::kEntityCopperGolemNoItemGet},  // SoundEvents.COPPER_GOLEM_ITEM_GET
            {kGettingNoItem, gen::sound::kEntityCopperGolemNoItemNoGet},
            {kDroppingItem, gen::sound::kEntityCopperGolemItemDrop},
            {kDroppingNoItem, gen::sound::kEntityCopperGolemItemNoDrop}};
        Game& g = t.g;
        if (s.ticks == kLidUp) {
            const auto open = [&](BlockPos pos, u32 chest) {  // ChestBlockEntity.startOpen: "if (!remove && ...)"
                const world::BlockEntityRef* ref = g.world_.block_entity(pos.x, pos.y, pos.z);
                if (ref && ref->data == chest) g.chest_opened(chest, t.row);
                t.row = g.ents_.by_slot(t.slot);
            };
            const bool first = !s.pair || right_half(s);
            if (!first) open(s.other, s.other_chest);
            open(s.pos, s.chest);
            if (s.pair && first) open(s.other, s.other_chest);
            if (t.row == kNone) return;
            set_opened(g, t, s.pos);
            set_state(g, t.row, kShown[s.what].state);
        }
        if (s.ticks == kSound) g.mob_play_sound(t.row, kShown[s.what].sound, 1.0f, 1.0f);
        if (s.ticks == kInteractionTime) {
            if (const CopperGolemOwn& o = own_of(t.mind); !s.pair && o.has_opened && has_open(g, o.opened, s.pos)) {
                g.chest_closed(s.chest, t.row);
                if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            }
            clear_opened(g, t);
        }
    }

    static void pick_up(T& t, Transport& s, Slots& at) {  // pickUpItems
        Game& g = t.g;
        g.equip_in_world(t.row, eq::kMainhand, transport::pick_up(at.count(), at));
        g.ents_.make_cold(t.row).drop_chance[eq::kMainhand] = kGuaranteedDrop;
        g.container_view_changed(at.c);
        begin_anew(t, s);
    }

    // putDownItem. What is left of it goes to the next chest: that it was at this one it goes on remembering.
    static void put_down(T& t, Transport& s, Slots& at) {
        Game& g = t.g;
        item::ItemStack& held = g.ents_.make_cold(t.row).worn[eq::kMainhand];
        const bool moved = transport::put_down(at.count(), at, held);
        const bool all = moved || held.empty();
        g.container_view_changed(at.c);
        if (moved)
            g.equip_in_world(t.row, eq::kMainhand, {});
        else
            g.worn_pending_.push_back(g.ents_.handle(t.row));  // (it has fewer of it, or none: shown with its next tick)
        if (all)
            begin_anew(t, s);
        else
            let_go(t, s);
    }

    // onReachedTarget: three seconds it stands there. Pushed off, it sets out again; and what is no container any more it leaves.
    static void stands_there(T& t, Transport& s) {
        if (!within(t, s, 2.0)) return set_out(t, s);
        ++s.ticks;
        Behaviors::set_look_target(t, Behaviors::block_tracker(s.pos));  // onTargetInteraction
        stand_still(t);
        if (s.what != Transport::kNothing) {
            at_chest(t, s);
            if (t.row == kNone) return;
        }
        if (s.ticks < kInteractionTime) return;
        if (!look_again(t.g, s)) return let_go(t, s);
        const ContainerView c = container(s);
        Slots at{t.g, c};
        switch (what_there(t, at)) {
            case Transport::kPickUp: pick_up(t, s, at); break;
            case Transport::kPutDown: put_down(t, s, at); break;
            default: let_go(t, s);
        }
        if ((t.row = t.g.ents_.by_slot(t.slot)) != kNone) set_out(t, s);
    }

    static bool can_start(T& t, const Row&, void*) { return !t.g.leashed(t.row); }
    static void start(T& t, const Row&, void*) { t.way().nav.below_surface = true; }  // setCanPathToTargetsBelowSurface
    static bool can_still_use(T& t, const Row&, void*) {
        return !ai::has_memory(*t.brain, *t.def, mobs::kMemoryTransportItemsCooldownTicks) && !t.g.panicking(t.row) &&
               !t.g.leashed(t.row);
    }
    static void stop(T& t, const Row&, void* state) {
        set_out(t, *static_cast<Transport*>(state));
        t.way().nav.below_surface = false;
    }
    static void tick(T& t, const Row& row, void* state) {
        Transport& s = *static_cast<Transport*>(state);
        const bool renewed = renew_target(t, row, s);
        if (!s.has_target) return stop(t, row, state);  // (it goes on running, till it is asked again: canStillUse)
        if (renewed) return;
        // (One after the other, and not one of the three: what the first makes of it the next goes on with in the same tick.)
        if (s.step == Transport::kQueuing && !in_use(t, s)) {  // onQueuingForTarget
            s.step = Transport::kTravelling;
            walk_to(t, row, s);
        }
        if (s.step == Transport::kTravelling) {  // onTravelToTarget
            if (within(t, s, 3.0) && in_use(t, s)) {
                stand_still(t);
                s.step = Transport::kQueuing;
            } else if (within(t, s, interaction_range(t))) {  // startOnReachedTargetInteraction
                if (!look_again(t.g, s)) return let_go(t, s);
                const ContainerView c = container(s);
                Slots at{t.g, c};
                s.what = what_there(t, at);
                s.step = Transport::kInteracting;
            } else {
                walk_to(t, row, s);
            }
        }
        if (s.step == Transport::kInteracting) stands_there(t, s);
    }

    // ---------------------------------------------------------------------------- how it is made

    // Its constructor: it looks for paths of forty-eight blocks and opens doors on them, is there for good, and does nothing
    // about chests for its first seconds. ("setMemory(TRANSPORT_ITEMS_COOLDOWN_TICKS, getRandom().nextInt(60, 100))": of the
    // brain it is made with. One that is read of a tag is another, and that memory has no codec: `loaded`.)
    static void made(Game& g, ai::Mind& m) {
        ai::nav_set_required_length(m.nav, 48.0f, static_cast<float>(g.ents_.attrs.value(m.slot, entity::attr::kFollowRange)));
        m.nav.can_open_doors = true;
        g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= entity::cold::kPersistent;
        own_of(m).next_weathering = CopperGolemOwn::kUnset;
        ai::Brain& b = *brain_of(m);
        if (ai::Memory* memory = ai::set_memory(b, brain_def(b.def), mobs::kMemoryTransportItemsCooldownTicks))
            memory->v.number = g.random_between(60, 99);
    }

    // finalizeSpawn: "playSpawnSound(); return super.finalizeSpawn(...)"
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        if (const u32 row = g.ents_.by_slot(slot); row != kNone) spawn_sound(g, row);
        g.finalize_shared(slot, group, reason);
    }
    static void spawn_sound(Game& g, u32 row) { g.mob_play_sound(row, gen::sound::kEntityCopperGolemSpawn, 1.0f, 1.0f); }

    // ---------------------------------------------------------------------------- it goes green

    // CopperGolem.tick, behind super's: updateWeathering(level, level.getRandom(), level.getGameTime()) - whatever else it does,
    // or does not (NoAI). A golem that is waxed, or whose time has not come, costs a comparison.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        i64& next = own_of(m).next_weathering;
        if (next == CopperGolemOwn::kWaxed) return false;
        const i64 now = static_cast<i64>(g.time_);
        if (UNLIKELY(next == CopperGolemOwn::kUnset)) {
            next = java_add(now, i64{g.random_between(kWeatheringFrom, kWeatheringTo)});
            return false;
        }
        const u32 age = weather(g, row);
        if (LIKELY(age != kOxidized)) {
            if (LIKELY(now < next)) return false;
            set_weather(g, row, age + 1);
            next = age + 1 == kOxidized ? 0 : java_add(next, i64{g.random_between(kWeatheringFrom, kWeatheringTo)});
            return false;
        }
        // canTurnToStatue: in a block of air, and "nextFloat() <= 0.0058f"
        const BlockPos at = block_position(g.ents_, row);
        if (!world::is_air(g.world_.block(at.x, at.y, at.z)) || g.random_float() > kTurnToStatue) return false;
        turn_to_statue(g, slot, row, at);
        return false;
    }

    // turnToStatue: an oxidized statue stands where it stood, in a pose that is drawn, turned as it was, with its name. What it
    // is sure to leave lies there, and it is gone; and so is its lead, which lies there too, while the rule entity_drops holds.
    static void turn_to_statue(Game& g, u32 slot, u32 row, BlockPos at) {
        const u32 pose = g.random_int(4);
        if (!g.golem_stands_still(row, at, pose)) return;  // (server/blocks/statues.cpp)
        if ((row = g.ents_.by_slot(slot)) == kNone) return;
        g.drop_preserved_equipment(row);
        if ((row = g.ents_.by_slot(slot)) == kNone) return;
        g.mob_play_sound(row, gen::sound::kEntityCopperGolemBecomeStatue, 1.0f, 1.0f);
        g.let_go(slot, g.entity_drops_);  // "if (getGameRules().get(ENTITY_DROPS)) dropLeash(); else removeLeash()"
        g.remove_entity(slot);
    }

    // thunderHit: Entity's, and then - once a bolt - it is a stage less green, and its time is drawn anew: of one that is not
    // waxed.
    static bool struck(Game& g, u32 row, u32 bolt) {
        const u32 slot = g.ents_.slot[row];
        g.thunder_hit(row);
        if ((row = g.ents_.by_slot(slot)) == kNone || g.changed_before(row, bolt)) return true;
        const u32 age = weather(g, row);
        ai::Mind* const m = g.mind_of(slot);
        if (age == kUnaffected || (m && own_of(*m).next_weathering == CopperGolemOwn::kWaxed)) return true;
        if (m) own_of(*m).next_weathering = CopperGolemOwn::kUnset;
        set_weather(g, row, age - 1);
        return true;
    }

    // ---------------------------------------------------------------------------- a hand on it

    // mobInteract
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const u32 slot = g.ents_.slot[row];
        const Inventory& inv = g.players_[pi].menu.inv;
        const item::ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: it changes)
        if (held.empty()) {
            // What it holds is thrown to who asks: BehaviorUtils.throwItem(this, equippedItem, player.position()).
            const item::ItemStack stack = g.equipment(row, eq::kMainhand);
            if (stack.empty()) return false;
            Behaviors::throw_item(g, slot, stack, {g.ents_.x[pi], g.ents_.y[pi], g.ents_.z[pi]});
            g.equip_in_world(g.ents_.by_slot(slot), eq::kMainhand, {});
            used = Game::Used::kSuccess;
            return true;
        }
        if (held.item() == it::kShears && g.shears_ready(row)) {
            g.shear_copper_golem(row, cb::Sound::kSourcePlayers);
            g.mob_sheared(slot, pi);
            g.hurt_and_break(pi, hand, 1);
            used = Game::Used::kSuccess;
            return true;
        }
        ai::Mind* const m = g.mind_of(slot);
        if (!m) return false;
        i64& next = own_of(*m).next_weathering;
        const BlockPos at = block_position(g.ents_, row);
        if (held.item() == it::kHoneycomb && next != CopperGolemOwn::kWaxed) {
            g.level_event(kWaxOn, at, 0);
            g.play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, at.x + 0.5, at.y + 0.5, at.z + 0.5, 1.0f,
                         1.0f);
            next = CopperGolemOwn::kWaxed;
            g.consume(pi, hand);  // usePlayerItem
            used = Game::Used::kSuccessServer;
            return true;
        }
        if (!item::is_axe(held.item())) return false;
        // An axe takes the wax off, and then the green, a stage a click.
        const bool waxed = next == CopperGolemOwn::kWaxed;
        const u32 age = weather(g, row);
        if (!waxed && age == kUnaffected) return false;
        g.entity_sound(slot, gen::sound::kItemAxeScrape, gen::physics::kEntity[g.ents_.type[row]].sound_source, 1.0f, 1.0f);
        g.level_event(waxed ? kWaxOff : kScrape, at, 0);
        next = CopperGolemOwn::kUnset;
        if (!waxed) set_weather(g, row, age - 1);
        g.hurt_and_break(pi, hand, 1);
        used = Game::Used::kSuccessServer;
        return true;
    }

    // ---------------------------------------------------------------------------- a hit, and its end

    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32) {
        return (death ? tables::kDeathSound : tables::kHurtSound)[weather(g, row)];
    }
    // actuallyHurt: "super.actuallyHurt(level, source, dmg); setState(CopperGolemState.IDLE)"
    static void actually_hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const u32 slot = g.ents_.slot[row];
        g.actually_hurt(row, source, damage);
        if ((row = g.ents_.by_slot(slot)) != kNone) set_state(g, row, kIdle);
    }
    // dropEquipment: "super.dropEquipment(level); dropPreservedEquipment(level)" - what it was given lies there however it died
    static void drops(Game& g, u32 row, const entity::DamageSource&) { g.drop_preserved_equipment(row); }

    // ---------------------------------------------------------------------------- its tag

    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const i64 next = own_of(const_cast<ai::Mind&>(m)).next_weathering;
        const u32 age = weather(g, row);
        if (all || next != CopperGolemOwn::kUnset) w.put_long("next_weather_age", next);
        if (all || age != kUnaffected) w.put_string("weather_state", kWeatherNames[age]);
        // (Its brain is written with nothing in it too: one that is read is made anew, without the time its constructor gave it
        // to begin with. Of a brain that remembers something it is there already.)
        if (!all && !g.has_brain_tag(row)) g.write_brain_tag(row, w);
    }
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        const nbt::Tag state = tag.get("weather_state");
        own_of(m).next_weathering = long_or(tag, "next_weather_age", CopperGolemOwn::kUnset);
        u32 age = kUnaffected;
        if (state.type == nbt::kString)
            for (u32 i = 0; i < std::size(kWeatherNames); ++i)
                if (state.str() == kWeatherNames[i]) age = i;
        set_weather(g, row, age);
    }
};

using Code = ClassCode<CopperGolem>;

constinit const BehaviorOps kBehaviorOpsTransportItemsBetweenContainers = {.can_start = Code::can_start,
                                                                           .start = Code::start,
                                                                           .can_still_use = Code::can_still_use,
                                                                           .tick = Code::tick,
                                                                           .stop = Code::stop,
                                                                           .state_size = sizeof(Transport)};

constinit const ClassHooks kHooksCopperGolem = {.after = Code::after,
                                                .hurt_sound = Code::hurt_sound,
                                                .actually_hurt = Code::actually_hurt,
                                                .drops = Code::drops,
                                                .struck = Code::struck,
                                                .made = Code::made,
                                                .finalize = Code::finalize,
                                                .loaded = Code::loaded,
                                                .write = Code::write,
                                                .interact = Code::interact};

// ---------------------------------------------------------------------------- what the blocks ask of it

// ContainerOpenersCounter.getEntitiesWithContainerOpen, of the golems: those that say they have the chest at `pos` open, of whom
// is within its box - it, grown by their reach and four blocks more. (Nobody else looks for them: who has none open is not in
// the list, and one that is gone is taken off it here.)
u32 Game::golems_at_chest(BlockPos pos) {
    u32 n = 0;
    for (usize i = 0; i < chest_golems_.size();) {
        const u32 row = ents_.resolve(chest_golems_[i]);
        ai::Mind* const m = row == kNone ? nullptr : mind_of(ents_.slot[row]);
        const CopperGolemOwn* o = m ? &Code::own_of(*m) : nullptr;
        if (!o || !o->has_opened) {
            chest_golems_[i] = chest_golems_.back();
            chest_golems_.pop_back();
            continue;
        }
        ++i;
        // (Most stand at another chest, and of those the block is not looked up: the other half of one is beside it.)
        if (o->opened.y != pos.y || std::abs(i64{o->opened.x} - pos.x) + std::abs(i64{o->opened.z} - pos.z) > 1) continue;
        constexpr double kReach = kInteractionRange + 4.0;
        const world::Aabb about{{pos.x - kReach, pos.y - kReach, pos.z - kReach},
                                {pos.x + 1.0 + kReach, pos.y + 1.0 + kReach, pos.z + 1.0 + kReach}};
        n += world::intersects(about, box_of(row)) && Code::has_open(*this, o->opened, pos) ? 1 : 0;
    }
    return n;
}

// CopperGolem.spawn(weatherState), of one that was just built: as green as what it is made of, and heard.
void Game::golem_built(u32 row, u32 weather) {
    Code::set_weather(*this, row, weather);
    Code::spawn_sound(*this, row);
}

}  // namespace server
