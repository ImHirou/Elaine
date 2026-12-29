// SPDX-License-Identifier: GPL-3.0-or-later
// Game: the tick thread. Drains packets from the reactors, advances the world, and flushes one
// buffer per player per tick.
//
// A player is an entity: its position, rotation and everything other players are shown live in
// the entity table (entity::Store), where players are the rows [0, players) - so a player's
// index here IS its entity index. What only a connection has stays here, split by access pattern:
//   * hot, bulk-iterated state in parallel arrays (SoA) indexed by that same index;
//   * everything touched only on join/leave/occasional packets in `Player` (cold).
// Removal is swap-with-last (the store does the same to its player rows), so all of it stays dense.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "ai/navigation.hpp"
#include "base/buf.hpp"
#include "base/workers.hpp"
#include "entity/damage.hpp"
#include "entity/grid.hpp"
#include "entity/store.hpp"
#include "entity/tracker.hpp"
#include "item/combat.hpp"
#include "item/equippable.hpp"
#include "item/food.hpp"
#include "net/reactor.hpp"
#include "phys/physics.hpp"
#include "phys/riding.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/access.hpp"
#include "server/blocks/sleep.hpp"
#include "server/boss_bars.hpp"
#include "server/chat_session.hpp"
#include "server/commands/command.hpp"
#include "server/commands/errand.hpp"
#include "server/commands/gone.hpp"
#include "server/commands/listener.hpp"
#include "server/console.hpp"
#include "server/custom_bars.hpp"
#include "server/end/dragon.hpp"
#include "server/end/end.hpp"
#include "server/entities/boats.hpp"
#include "server/entities/experience.hpp"
#include "server/entities/fishing.hpp"
#include "server/entities/gathered.hpp"
#include "server/entities/hanging.hpp"
#include "server/entities/leashes.hpp"
#include "server/entities/minecarts.hpp"
#include "server/entities/vehicles.hpp"
#include "server/everyone.hpp"
#include "server/forced_chunks.hpp"
#include "server/game_events.hpp"
#include "server/items/food.hpp"
#include "server/items/framed_line.hpp"
#include "server/items/inventory.hpp"
#include "server/items/maps.hpp"
#include "server/login/prelogin.hpp"
#include "server/mail.hpp"
#include "server/mobs/custom_spawners.hpp"
#include "server/mobs/fangs.hpp"
#include "server/mobs/horses.hpp"
#include "server/mobs/merchants.hpp"
#include "server/mobs/mounts.hpp"
#include "server/mobs/raids.hpp"
#include "server/mobs/spawning.hpp"
#include "server/note.hpp"
#include "server/packs/library.hpp"
#include "server/precipitation.hpp"
#include "server/records/deeds.hpp"
#include "server/records/records.hpp"
#include "server/records/score_holders.hpp"
#include "server/records/scoreboard.hpp"
#include "server/save/files.hpp"
#include "server/save/particle_tags.hpp"
#include "server/save/player_data.hpp"
#include "server/save/world_info.hpp"
#include "server/setting.hpp"
#include "server/settings.hpp"
#include "server/shared.hpp"
#include "server/tick_rate.hpp"
#include "server/travel.hpp"
#include "server/waypoints.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"
#include "world/fluid.hpp"
#include "world/generator.hpp"
#include "world/poi.hpp"
#include "worldgen/generator.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace proto::gen::mobs {
struct SoundSet;
struct ClassMask;
}  // namespace proto::gen::mobs
namespace proto::gen::dispense {
struct Behavior;
struct List;
}  // namespace proto::gen::dispense
namespace item {
struct DispenseBehavior;  // item/dispense_behavior.hpp
}
namespace entity {
struct VariantChoice;  // entity/variant_choice.hpp
}
namespace worldgen {
class Decorator;    // (worldgen/feature.hpp, which is large)
struct PlaceWorld;  // (worldgen/place.hpp, which is with it)
}  // namespace worldgen
namespace world {
struct PortalShape;  // (world/portal_shape.hpp)
}

namespace server {
namespace record {
struct Of;  // server/save/persist.hpp
struct Unread;
}  // namespace record
struct LootWork;                                          // server/items/loot_context.hpp
namespace of_place = proto::gen::environment::attribute;  // Game::says
namespace packs {
struct Draws;  // server/packs/int_provider.hpp
struct Environment;
class Surroundings;  // server/packs/environment.hpp
}  // namespace packs
namespace loot {
struct Who;
struct Drop;
struct Params;
}  // namespace loot
namespace pickup {
struct Bases;
}  // namespace pickup
struct KeptLine;  // (server/commands/kept_lines.hpp)
struct LineSelector;
struct ProfilingState;  // server/commands/perf.hpp

// StringUtil.isAllowedChatCharacter for every character of a line: no control characters, no
// section sign (server/chat.cpp).
bool chat_allowed(std::string_view s);

// The block kinds whose block entity is a Chest (Game::chests_): a chest of any kind, and a barrel.
// ...and, since redstone, a hopper, a dropper and a dispenser: the same stacks behind a smaller menu. A shelf's
// three have no menu at all (server/blocks/shelves.cpp), nor has a decorated pot's one (server/blocks/decorated_pots.cpp).
constexpr bool chest_kind(u32 kind) {
    namespace k = proto::gen::block_kind;
    return kind == k::kChest || kind == k::kBarrel || kind == k::kHopper || kind == k::kDropper || kind == k::kDispenser ||
           kind == k::kCrafter || kind == k::kShelf || kind == k::kShulkerBox || kind == k::kDecoratedPot ||
           kind == k::kChiseledBookshelf || kind == k::kEnderChest || kind == k::kJukebox || kind == k::kCampfire ||
           kind == k::kBrewingStand || kind == k::kLectern;
}
// ...of those, the ones whose block entity is no BaseContainerBlockEntity: stacks that are seen, or none at all - no
// name, no lock, no loot table.
constexpr bool bare_container(u32 kind) {
    namespace k = proto::gen::block_kind;
    return kind == k::kShelf || kind == k::kChiseledBookshelf || kind == k::kEnderChest || kind == k::kJukebox ||
           kind == k::kCampfire || kind == k::kLectern;
}
// Container: whatever holds stacks that a hopper, `/item` or a jukebox under it reaches - an ender chest's block entity holds
// nothing, and a campfire's and a lectern's are no Container.
constexpr bool container_kind(u32 kind) {
    namespace k = proto::gen::block_kind;
    return kind == k::kFurnace || (chest_kind(kind) && kind != k::kEnderChest && kind != k::kCampfire && kind != k::kLectern);
}
// BaseContainerBlockEntity: what has a name, a lock and stacks.
constexpr bool base_container(u32 kind) {
    namespace k = proto::gen::block_kind;
    return kind == k::kFurnace || (chest_kind(kind) && !bare_container(kind) && kind != k::kDecoratedPot);
}
// ...and the ones that keep numbers beside their stacks (Chest::num): a record of their own on disk.
constexpr bool numbered(u32 kind) {
    namespace k = proto::gen::block_kind;
    return kind == k::kChiseledBookshelf || kind == k::kJukebox || kind == k::kCampfire || kind == k::kBrewingStand ||
           kind == k::kLectern;
}
// ItemStack.getHoverName: the stack's custom name, or its item's (server/commands/commands.cpp). `custom_name`: it is the
// stack's CUSTOM_NAME.
text::Text item_hover_name(const ItemStack& stack, bool* custom_name = nullptr);
// What somebody decides the size of - a name, what goes before one, what a stack is - may be in a line for everybody: is it no
// more than `most` bytes, and nested no deeper than a client reads (server/commands/commands.cpp)?
bool fits_a_line(std::span<const u8> tag, usize most);
// AnvilBlock.damage: the state of an anvil that is the worse for a fall or for its use - Section::kNoState: none
// (server/blocks/anvil.cpp).
world::BlockState damaged_anvil(world::BlockState state);
// #copper_chests, of a block of kind kChest: it weathers, or is one that would but for its wax
// (BlockInfo::alt[2], see kPlaceChest).
constexpr bool copper_chest(const world::BlockInfo& chest) { return chest.weather != 0 || chest.alt[2] != 0; }

// Avatar.POSES: how wide and how high a player is in the pose it has, and where its eyes are. What
// sleeps is LivingEntity.SLEEPING_DIMENSIONS, a fifth of a block each way; what lies in the water
// or squeezes under a block is the low one.
struct PoseSize {
    float width, height, eyes;
};
constexpr PoseSize pose_size(u32 pose_now) {
    switch (pose_now) {
        case proto::gen::pose::kStanding: return {0.6f, 1.8f, 1.62f};
        case proto::gen::pose::kCrouching: return {0.6f, 1.5f, 1.27f};
        case proto::gen::pose::kSleeping: return {0.2f, 0.2f, 0.2f};
        default: return {0.6f, 0.6f, 0.4f};
    }
}

// The chunk a block coordinate is in (SectionPos.blockToSectionCoord).
inline i32 chunk_of(double v) { return proto::floor_int(v) >> 4; }

// EntitySectionStorage.forEachAccessibleNonEmptySection: who is asked for in a box is looked for in the sections up to the one
// its top is in ("posToSectionCoord(bb.maxY + 0.0)"), and is kept in the one its feet are in. So who reaches down out of its
// own section - a shulker alone, which opens downwards from a ceiling - is not there for whoever is wholly under the border.
inline bool out_of_search(double feet, double top) { return chunk_of(feet) > chunk_of(top); }
// ...and of the rest of those sections: they begin four blocks under the box, and two outside of each of its sides - "bb.minX
// - 2.0", "bb.minY - 4.0", "bb.maxX + 2.0" ... So what is wider than four blocks - a cloud, a dragon - and has its middle farther
// off is not found, though its box may meet this one. (Game::in_search: by its row.)
inline bool in_search(double x, double y, double z, const world::Aabb& box) {
    return chunk_of(x) >= chunk_of(box.min[0] - 2.0) && chunk_of(x) <= chunk_of(box.max[0] + 2.0) &&
           chunk_of(y) >= chunk_of(box.min[1] - 4.0) && !out_of_search(y, box.max[1]) &&
           chunk_of(z) >= chunk_of(box.min[2] - 2.0) && chunk_of(z) <= chunk_of(box.max[2] + 2.0);
}

// What a feature of world generation is placed with in the live world (server/blocks/trees.cpp).
struct LiveFeatures;
struct TestRun;    // (server/tests/runner.hpp)
struct LiveWork;   // (server/live_features.hpp)
struct LiveNotes;  // ...
struct LiveFeaturesFree {
    void operator()(LiveFeatures* p) const;
};

struct RailState;

struct PortalLevel;  // (server/blocks/portal_blocks.cpp)

class Game {
  public:
    // `dimension`: which of the server's dimensions this game is (server/dimensions.hpp) - and so
    // which of its owners (owner_of). `mail`: how it talks to the hub (server/hub.hpp) - which has
    // what a server has one of: a player comes from it, what is kept of one goes to it, and so do
    // the console's lines, what the other games say and the word to stop. `world`: where the
    // world is kept and what makes its chunks (server/save/world_info.hpp); `workers`: this game's port
    // of the threads that read, write and generate them - which ring this game's bell (Mail::bell).
    // `shared`: what the server has one of and a game needs at once (server/shared.hpp). `ops`: the
    // operators, as ops.json has them.
    Game(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, u32 dimension,
         const WorldInfo& world, base::Workers& workers, Shared& shared, std::vector<Op> ops);
    ~Game();

    // Blocks, on this game's thread: until the hub says the server stops, or `/stop` is run here -
    // and then until the players are out and the world is on the disk.
    void run();

    // The command tree: where a command is added (server/commands/command.hpp says how). Players are
    // sent the tree again at the end of the tick in which it changed.
    cmd::Registry& commands() { return commands_; }
    // The server's own commands, into any registry: a function of a data pack is held against one before a game has it.
    static void fill_commands(cmd::Registry& r);

    // One mob's tick, to its mind (server/mobs/goals.hpp): what a goal - the server's, later a plugin's - works on.
    struct MobTick;
    // A ConversionTracker of a mob class: what it counts, and what it becomes (server/mobs/mob_monsters.cpp).
    struct Conversion;

  private:
    struct Commands;  // the server's own commands (server/commands/commands.cpp)
    struct Slots;     // Entity.getSlot, Container.getSlot (server/items/slots.hpp)
    struct Sculk;     // a charge of sculk as it spreads (server/blocks/sculk.cpp)
    struct Enchants;  // what the enchantments of data packs do (server/entities/enchantment_effects.hpp)
    struct Here;      // the level, as a provider of blocks of a data pack asks it (server/items/state_level.hpp)
    struct Criteria;  // the triggers of advancements (server/records/criteria.hpp)
    struct Teams;     // who joins a team and leaves it, and /team (server/records/teams.hpp)
    struct Tracks;    // what a player is in the middle of, who is credited with a death (server/records/tracks.hpp)
    struct Scores;    // the scoreboard, as a game has it (server/records/scores.hpp)
    friend bool score_holders(cmd::Invocation& in, std::string_view argument, bool wildcard, std::vector<ScoreHolder>& out);
    struct Gate;        // who may come in, as commands have it (server/commands/access.hpp)
    struct Borders;     // /worldborder (server/world_border.hpp)
    struct Assorted;    // /tag, /enchant, /random, /spreadplayers, /fetchprofile, /stopwatch (server/commands/assorted.hpp)
    struct Tables;      // loot tables, conditions and modifiers that are read while the server runs (server/items/loot_level.hpp)
    struct Shown;       // what a command puts on a client's screen (server/commands/shown.hpp)
    struct Land;        // the commands that change or hold the land (server/commands/land.hpp)
    struct Structures;  // a structure template in the live world (server/structures.hpp)
    struct Testing;     // /test (server/commands/test.hpp)
    struct TestRunner;  // what runs tests (server/tests/runner.hpp)
    struct TestBlocks;  // a test instance block, and the room its test has (server/tests/instance.hpp)
    struct Locator;     // the locator bar, and /waypoint (server/locator.hpp)
    struct Run;         // the lines it has read, and the run of commands that is under way (server/commands/run.hpp)
    // (Ahead of whatever keeps a line beside its words - command blocks, carts: it is taken apart behind them.)
    std::unique_ptr<Run> run_;
    struct DataAccess;  // what an entity, a block, a storage has, as one tag (server/commands/data_access.hpp)
    struct Packs;       // the data packs, what runs by itself of them, /datapack, /reload, /schedule (server/packs/packs.hpp)
    struct Profiling;   // `/perf`, `/debug start`, and what the loop is timed by for them (server/commands/perf.hpp)
    friend struct cmd::Invocation;

    static constexpr u32 kNone = ~0u;
    static constexpr u32 kOutInitial = 8192;  // first size of a player's per-tick output buffer
    static constexpr u64 kNever = ~0ull;      // a tick that does not come
    // ServerGamePacketListenerImpl.clampHorizontal, clampVertical: as far as a client may say that it, or what it steers, is
    static constexpr double kMaxHorizontal = 3.0E7, kMaxVertical = 2.0E7;

    // dirty_ bits: what a player's tick has to look at again. (A new one is named in the assertion beside dirty_ as well.)
    static constexpr u8 kMenuDirty = 1;   // slots may differ from what the client was told (Menu::send_changes)
    static constexpr u8 kMenuTold = 128;  // a packet of this loop has had all of a menu told: the next waits for the loop's end
    static constexpr u8 kEquipDirty = 2;  // hands or armour may differ from what viewers were told
    static constexpr u8 kAttrDirty = 4;   // ServerPlayer.updatePlayerAttributes has something to look at
    static constexpr u8 kAttrFresh = 8;   // its first tick of its own is still to come (LivingEntity.aiStep)
    static constexpr u8 kLeaving = 16;    // it is marked to go to another dimension when this loop ends (departures_)
    // Its view is not where it is, or not as wide as its client asks for (update_views).
    static constexpr u8 kViewBehind = 32;
    // Its arm swings in another way than those who see it were told last (Game::swing).
    static constexpr u8 kSwingOwed = 64;

    // How a block is set: the flags of Level.setBlock that mean something here (Block.UPDATE_*).
    static constexpr u32 kUpdateNeighbors = 1;  // the six neighbours hear neighborChanged
    static constexpr u32 kUpdateClients = 2;    // (every change is broadcast - but one that is kUpdateUnseen)
    // UPDATE_INVISIBLE without UPDATE_CLIENTS (vanilla's 260: the age of sugar cane and of a cactus): no client is
    // told. Named, and not read off a missing kUpdateClients: a change made here without either is still shown.
    static constexpr u32 kUpdateUnseen = 4;
    static constexpr u32 kUpdateKnownShape = 16;     // the neighbours' shapes are left alone
    static constexpr u32 kUpdateSuppressDrops = 32;  // a neighbour that breaks of it drops nothing
    static constexpr u32 kUpdateMoveByPiston = 64;
    static constexpr u32 kUpdateSkipWireShape = 128;  // UPDATE_SKIP_SHAPE_UPDATE_ON_WIRE: dust is not asked for its shape
    static constexpr u32 kUpdateSkipContainer = 256;  // SKIP_BLOCK_ENTITY_SIDEEFFECTS: what a container held is not spilled
    static constexpr u32 kUpdateSkipOnPlace = 512;    // the new block is not told it was placed
    static constexpr u32 kUpdateAll = kUpdateNeighbors | kUpdateClients;
    // Level.setBlock(pos, state, 260): the age alone changed - no neighbour hears of it, no client is told.
    static constexpr u32 kUpdateAged = kUpdateUnseen | kUpdateSkipContainer;
    static constexpr i32 kUpdateLimit = 512;              // Block.UPDATE_LIMIT: how deep one change's shape updates may nest
    static constexpr u32 kLevelEventDestroyBlock = 2001;  // LevelEvent.PARTICLES_AND_SOUND_DESTROY_BLOCK: `data` is the state
    static constexpr u32 kLevelEventBlockBits = 2014;     // LevelEvent.PARTICLES_DESTROY_BLOCK: the same, and nothing is heard
    // Relative: which parts of a teleport its client takes as offsets from where it is.
    static constexpr u32 kRelX = 1, kRelY = 2, kRelZ = 4, kRelYRot = 8, kRelXRot = 16, kRelDeltaX = 32, kRelDeltaY = 64,
                         kRelDeltaZ = 128, kRelRotateDelta = 256;
    static constexpr u32 kRelAll = 511;                       // Relative.ALL
    static constexpr u32 kLevelEventLavaFizz = 1501;          // LevelEvent.LAVA_FIZZ: a hiss and smoke where lava met something
    static constexpr u32 kLevelEventExtinguishFire = 1009;    // LevelEvent.SOUND_EXTINGUISH_FIRE: a fire is put out
    static constexpr u32 kLevelEventWaterEvaporating = 2009;  // LevelEvent.PARTICLES_WATER_EVAPORATING: a cloud where water went

    struct Player {
        u32 reactor = 0, slot = 0, gen = 0;
        Address address{};  // ServerPlayer.getIpAddress (moved as it is, as all that is its connection's)
        Uuid uuid;
        std::string name;
        std::vector<u8> profile_wire;  // uuid + name + properties as sent in tab-list entries; encoded once
        i32 threshold = proto::kNoCompression;
        u32 teleport_id = 0;
        bool awaiting_teleport = false;
        std::array<double, 3> awaited{};  // awaitingPositionFromClient: where that put it, and it is once it has answered
        u32 awaiting_since = 0;           // awaitingTeleportTime, of its `ticks`: asked again twenty later (Game::awaits_answer)
        u64 awaiting_loop = kNever;  // ...and in which loop of the server's it was asked: none hears of it before that is over
        // The view distance its client has asked for since its view was last looked at (kViewBehind); 0: none.
        u8 view_asked = 0;
        bool keepalive_pending = false;
        u64 keepalive_id = 0;
        u64 keepalive_sent_ns = 0;  // when it was last asked
        u64 keepalive_due_ns = 0;   // when it is asked again, or must have answered (Game::keepalives)
        u32 latency_ms = 0;
        // ServerPlayer.lastActionTime: Util.getMillis() when it last did something (resetLastActionTime) - what
        // player-idle-timeout is counted from.
        u64 last_action_ms = 0;
        // Block actions are ignored until the client reports it finished loading, or this tick
        // (ServerGamePacketListenerImpl.clientLoadedTimeoutTimer).
        u64 loaded_at_tick = 0;
        bool shift = false;  // sneak key held (player_input)
        u8 input = 0;        // ServerPlayer.lastClientInput: all of its keys (sb::PlayerInput::k*)
        // ServerGamePacketListenerImpl's of what it steers (server/riding.cpp): lastVehicle - what it sat on and steered as its
        // last tick ended -, where that was then (vehicleFirstGoodX ...), where its client's word has put it since
        // (vehicleLastGoodX), and the tick its client was last told where that is (vehiclePositionLastResetAt).
        entity::Handle steers = 0;
        std::array<double, 3> vehicle_first{}, vehicle_good{};
        // Entity.computeSpeed: where it was as its last tick looked (x, z), and - of who sits on something - whether that is
        // elsewhere than the tick before (hasMovedHorizontallyRecently). No number before its first tick: nobody moves in that.
        std::array<double, 2> was_at{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
        bool went_across = false;
        u32 vehicle_told = 0;
        bool heavy_modifiers =
            false;                    // the log has said that what it wears has more modifiers than count (change_worn_modifiers)
        u32 debug_subscriptions = 0;  // ServerPlayer.requestedDebugSubscriptions: a bit a minecraft:debug_subscription
        u32 debug_told = 0;           // ...and those it is told of (TrackingDebugSynchronizer.subscribedPlayers)
        bool flying = false;          // Abilities.flying: in flight (player_abilities, and what its mode makes of it)
        // ServerPlayerGameMode: the game mode, and the one before it (-1: there was none).
        GameType mode = GameType::kCreative;
        i8 prev_mode = -1;
        // ServerPlayer.camera: the entity it looks through, as a spectator; kNoCamera: itself.
        static constexpr entity::Handle kNoCamera = ~0ull;
        entity::Handle camera = kNoCamera;
        // ...or a part of the dragon that `camera` is (an EnderDragonPart is an entity to it): which, and one; 0: none. And where
        // that part was when it was last there: it stays where the dragon left it.
        u8 camera_part = 0;
        double camera_at[3] = {0, 0, 0};
        Abilities abilities() const { return abilities_of(mode, flying); }
        bool instabuild() const { return mode == GameType::kCreative; }  // hasInfiniteMaterials, preventsBlockDrops
        bool may_fly() const { return mode == GameType::kCreative || mode == GameType::kSpectator; }
        bool may_build() const { return abilities().may_build; }
        bool spectator() const { return mode == GameType::kSpectator; }
        // ServerPlayerGameMode, of the block it is mining (server/blocks/mining.cpp): the fields are
        // vanilla's, and so is what they are when nothing was ever mined.
        struct Mining {
            u32 ticks = 0;                  // gameTicks: the ticks this player has had
            u32 start = 0;                  // destroyProgressStart: the tick the block was begun at
            u32 delayed_start = 0;          // delayedTickStart
            i32 last_stage = -1;            // lastSentState: the cracks the others were shown last
            proto::BlockPos pos{};          // destroyPos
            proto::BlockPos delayed_pos{};  // delayedDestroyPos
            u8 direction = 0;               // destroyDirection: the face it is mined from
            bool destroying = false;        // isDestroyingBlock
            bool delayed = false;           // hasDelayedDestroy: let go of too early, and counted on
        } mining;
        // EntityFluidInteraction, of the one thing a player's is asked for here: was it in
        // water, and were its eyes, when its last tick looked (Game::update_swimming).
        bool in_water = false, eyes_in_water = false;
        // LivingEntity.swingState: the tick the arm last started to swing in, and for how long.
        u64 swing_tick = kNever;
        i32 swing_len = 0;
        // ...how it swings, and how many swings of that tick have been told as they came (Game::swing).
        proto::Swing swing_how{};
        u8 swing_hand = 0, swings_told = 0;
        // teleport_to_entity: the tick one was answered in, and whom another of that tick names (run_waiting_jumps).
        bool jump_waits = false;
        u64 jump_tick = kNever;
        Uuid jump_to{};
        // ServerGamePacketListenerImpl.dropSpamThrottler, as of drop_spam_tick: +20 for each
        // stack thrown out of the creative inventory, -1 a tick.
        u32 drop_spam = 0;
        u64 drop_spam_tick = 0;
        // Bytes of stacks with components this client sent of late, as of heavy_inflow_tick (admit_heavy).
        u32 heavy_inflow = 0;
        u64 heavy_inflow_tick = 0;
        MapThrottle maps_made;     // the maps it made of late
        MapThrottle maps_carried;  // ...and those it began to carry (MapThrottle::kCarry)
        // The compasses it carries whose lodestone's chunk was not there and is asked for until it has been (look_for_lodestone):
        // whether it was, and when one was asked for last.
        struct Sought {
            item::PatchId compass;
            bool seen;
        };
        std::vector<Sought> lodestones_sought;
        u64 lodestone_sought_at = 0;
        u16 map_at[inv::kSize] = {};  // where among the holders of the map in each slot it was found last: looked at first
        // ...and commandSpamThrottler: +20 for each command, -1 a tick, up to 20 a second of the threshold.
        u32 command_spam = 0;
        u64 command_spam_tick = 0;
        u32 chat_spam = 0;  // chatSpamThrottler: the same for what is said
        u64 chat_spam_tick = 0;
        // ServerGamePacketListenerImpl.chatSession and signedMessageDecoder: what its client signs its chat with, once it has
        // said so and Mojang's keys say that it is this player's. Null: none, as everybody's is in offline mode.
        std::unique_ptr<chat::Session> chat_session;
        ClientSays said;        // custom_payload: what its client has said of itself
        u64 keys_shown_ms = 0;  // chat_session_update: how far ahead of the time what it has shown is counted (may_show_key)
        bool keys_passed_over = false;  // ...and whether the log has said that it is too much
        bool chat_refused = false;      // what it said last was refused, and the log has said so (Game::chat_refused)
        // What its packets have had everyone near be told of late, as of loud_tick (Game::may_be_loud).
        u32 loud = 0;
        u64 loud_tick = 0;
        u8 level = cmd::kAll;  // PermissionLevel: 0, or what the ops list gives
        Menu menu;             // the inventory, the menu that is open, and what the client knows of both
        // The menu that is open, when it is not the player's own: its number
        // (ServerPlayer.containerCounter, 1..100), the block it was opened on, and for a chest
        // or a furnace the block entities behind it (chests_ / furnaces_; a double chest has two).
        u32 container_counter = 0;
        // ...or whose screen it is, where that is an entity's: a boat's, a cart's (open_hold), a horse's; 0: nobody's. It closes
        // when that is gone or out of reach (menu_still_valid).
        entity::Handle open_entity = 0;
        proto::BlockPos open_pos{};
        u32 open_data[2] = {kNone, kNone};
        u32 open_jukebox = kNone;      // the jukebox under the chest whose menu is a JukeboxMenu: whose playlist that shows
        u64 take_sound_tick = kNever;  // a station's lastSoundTime: the tick its menu last sounded a result taken
        bool open_counted = false;     // ...and whether they count who has them open: what has a lid, no dispenser and no cart
        // stopOpen of them, as the menu is closed: who watches *now* is not counted down ("if (containerUser.getLivingEntity().
        // isSpectator())"), whatever they were as they opened it - what ticks counts again without them meanwhile (chest_users).
        bool counted_down() const { return open_counted && !spectator(); }
        // Player.enderChestInventory (PlayerEnderChestContainer): what an ender chest shows this player, whichever
        // one it opens - and whether the menu that is open shows it (open_data[0] is then the chest whose lid is up).
        ItemStack ender[Chest::kSlots];
        bool open_ender = false;
        // Bytes of components that what it did has copied of late, as of copied_tick (admit_copy) - and when what its client was
        // told of its menus was last forgiven (menu_in_time).
        u64 copied = 0, copied_tick = 0, menu_told_tick = 0;
        // What is on disk of this player (save_player): the tick it was last looked at for
        // saving, and a hash of the bytes that were written then.
        u64 saved_tick = 0;
        u64 saved_hash = 0;
        std::vector<Uuid> kept_vehicle;  // what it rode as its file has it: that one, then who else was on it (file_has_vehicle)
        u64 let_go_tick = 0;  // when what it got off is written with its chunk; 0: nobody waits for that (vehicle_let_go)
        // ---- health and death (server/entities/damage.cpp). Its health is the entity table's, what a
        // hit leaves behind is its Mover's (Vitals); here is what only a player has.
        float sent_health = -1.0e8f;  // ServerPlayer.lastSentHealth: what its client was last told (set_health)
        // ---- hunger (server/items/food.hpp, Game::tick_food): FoodData, and what its client was last told
        // of it (lastSentFood, lastFoodSaturationZero) - set_health goes out when one of the three is
        // another than it was.
        Food food;
        i32 sent_food = -99999999;
        bool sent_saturation_zero = true;
        // ServerPlayer.lastRecordedHealthAndAbsorption, ...FoodLevel, ...: what the criteria of the scoreboard were last told of
        // (Game::Scores::tick) - the player's in every dimension, and a new one's when it comes back from death.
        struct Recorded {
            float health = 1.4e-45f;  // Float.MIN_VALUE
            i32 food = INT32_MIN, air = INT32_MIN, armor = INT32_MIN, xp = INT32_MIN, level = INT32_MIN;
        } recorded;
        u32 ticks = 0;  // Entity.tickCount, of the ticks this body has had: what a peaceful world's regeneration goes by
        // ---- experience (server/entities/experience.hpp, server/entities/experience.cpp): what it has, and what its
        // client was last told it has in all (ServerPlayer.lastSentExp) - set_experience goes out when
        // that is another, and a write that is to be told makes it one (kXpUnsent).
        Experience xp;
        static constexpr i32 kXpUnsent = -1;
        i32 sent_xp = -99999999;
        u8 take_xp_delay = 0;  // Player.takeXpDelay: the ticks until it takes another orb
        // Player.enchantmentSeed (XpSeed): what an enchanting table's offers are drawn from - 0 for a player that is
        // new, another of its random source's after every enchantment (server/blocks/enchanting.cpp).
        i32 enchant_seed = 0;
        Warnings warnings;  // ServerPlayer.wardenSpawnTracker
        // Player.postEffects: the shaders its picture goes through, by their names, in the order they were added - what they are
        // its client knows (/posteffect). `post_effects_dirty`: they are others than it was told (tell_post_effects).
        std::vector<std::string> post_effects;
        bool post_effects_dirty = false;
        // ServerPlayer.raidOmenPosition: where its bad omen became a raid omen, which is the place of the raid that comes of that
        // (server/entities/effects.cpp).
        bool has_raid_omen_at = false;
        proto::BlockPos raid_omen_at{};
        // ---- its arm (server/entities/combat.cpp). Player.attackStrengthTicker is `ticks - attack_reset`: the
        // tick the arm last began to rest in - a punch, a hit, another item in the hand.
        u32 attack_reset = 0;
        // LivingEntity.currentImpulseImpactPos and currentImpulseContextResetGraceTime: a fall after a mace's blow or
        // a charge of wind hurts only by what lies below where that was. (Game::begin_impulse; of the place a fall asks
        // the height alone.)
        bool impulse = false;
        u8 impulse_grace = 0;
        bool dusty = false;  // ServerPlayer.spawnExtraParticlesOnFall: it came down on somebody with a mace, and has yet to land
        double impulse_y = 0, impulse_x = 0, impulse_z = 0;
        // LivingEntity.recentKineticEnemies: what the spear it holds out has touched, and at which
        // tick of the game - not again for the weapon's contact cooldown. Empty but while it charges.
        struct Stabbed {
            entity::Handle whom;
            u64 at;
            bool lives;  // "e instanceof LivingEntity": it may be gone when they are counted (SPEAR_MOBS)
        };
        std::vector<Stabbed> stabbed;
        // ---- what it is using (server/items/eating.cpp). LivingEntity.useItem, useItemRemaining and the hand:
        // the item it began with, and the ticks left - none: it uses nothing.
        struct Use {
            u16 item = 0;  // (0 of one that goes on: an eye of ender was the last of its stack, and nothing is held up)
            u8 hand = 0;
            i32 remaining = 0;
        } use;
        // The trident that takes it along (server/entities/tridents.cpp): LivingEntity.autoSpinAttackTicks - how long yet -,
        // autoSpinAttackDmg - what whoever it touches is hurt by - and autoSpinAttackItemStack, as its place in the inventory.
        // That it spins at all is its flag (living_flag::kSpinAttack: Game::spinning).
        struct Spin {
            i32 ticks = 0;
            float damage = 0;
            u8 at = 0;
        } spin;
        // ItemCooldowns: the groups of items it may not use yet (item::cooldown_group: an item, or a name), and for how many more
        // of its own counts of them. What is left and not a tick to end at: the count comes at the end of the player's tick, so
        // what it finishes within one is counted a first time in the same.
        struct Cooldown {
            u16 item;
            i32 left;           // none of one that is over with the next count, and keeps nothing from being used
            std::string group;  // ...its name, where it is no item's
        };
        // A stack says what its group is called and how long that waits, up to three years: whoever makes them up has so many,
        // and one more ends the one that is over soonest.
        static constexpr usize kMostCooldowns = 64;
        std::vector<Cooldown> cooldowns;
        // Player.fishing: the hook it has out (Game::hook_of), 0 for none. One of another dimension, and one that left with its
        // chunk, are nobody here, and it has them out all the same (Game::let_go_of_hook).
        entity::Handle fishing = 0;
        // It died: its client shows the death screen, and nothing it sends acts until it asks to
        // come back (ServerGamePacketListenerImpl.waitingForRespawn).
        bool dead = false;
        bool put_out = false;  // it was told to go (kick), and leaves with this loop (let_go)
        // CombatTracker: the hits it took of late - what a death message is made of - and whether
        // something alive is hurting it (player_combat_enter / _end).
        struct CombatEntry {
            u32 type;                      // the damage type
            entity::Handle cause, direct;  // DamageSource.getEntity / getDirectEntity, 0 for none
            float damage;
            float fall_distance;  // how far it had fallen when it was hit
            u8 location;          // FellFromLocation, kFall*: where it was when it was hit (0: nowhere to speak of)
        };
        std::vector<CombatEntry> combat;
        // Its body between its own ticks: the legs its packets made since the last one
        // (Entity.movementThisTick), the last of them (ServerPlayer.lastKnownClientMovement), and what
        // it last climbed (LivingEntity.lastClimbablePos, as a FellFromLocation; 0 once it has landed).
        phys::Movement legs[phys::kPlayerLegs];
        u8 leg_count = 0;
        u8 heard = 0;  // how often the others have heard it since then: steps, strokes, splashes (Game::may_be_heard)
        u8 climbed = 0;
        double known[3] = {0, 0, 0};
        // ServerGamePacketListenerImpl.firstGoodX: where its last tick began - or where it was put since by what says so
        // (Game::reset_position). There its tick ends as well, wherever that took it (`goes_back`: Game::go_back).
        std::array<double, 3> first_good{};
        bool goes_back = false;
        u32 support_sent = 0;  // lastSupportedBlocksSend, of its `ticks` (Game::send_support_blocks)
        // "receivedMovePacketCount - knownMovePacketCount": its movement packets since that tick, as far as a byte counts.
        u8 moves = 0;
        // It moved too quickly, or wrongly - itself or what it steers -: when the log last said so, and how often it did since
        // (Game::may_say).
        struct Said {
            u64 at = kNever;
            u32 unsaid = 0;
        } quick_said, wrong_said;
        // clientIsFloating and aboveGroundTickCount: by its client's last word it hangs in the air, and for so many ticks it has
        // - and clientVehicleIsFloating, aboveGroundVehicleTickCount, of what it steers (Game::tick_aloft).
        struct Aloft {
            bool floats = false, vehicle_floats = false;
            i32 ticks = 0, vehicle_ticks = 0;
            bool any() const { return floats || vehicle_floats || (ticks | vehicle_ticks) != 0; }
        } aloft;
        // The server's part in how it goes, beside what its client says: what its own travel goes by (phys::player_tick), but
        // for its velocity, which is the entity table's like anybody's (Entity.deltaMovement).
        phys::OwnWay own;
        bool moved_this_tick = false;   // receivedMovementThisTick: a packet moved it since its client's last tick ended
        bool placed_this_tick = false;  // receivedPositionThisTick: ...and one named a place, which a tick does once
        bool taking_damage = false, in_combat = false;
        i32 last_damage_tick = 0, combat_start_tick = 0, combat_end_tick = 0;  // ...in its own ticks (tick_count)
        // ---- sleep (server/blocks/beds.cpp). Whether it sleeps and where is the entity table's
        // (LivingEntity.SLEEPING_POS_ID); here is Player.sleepCounter: up to a hundred while it sleeps -
        // deep enough then for a night to be skipped - and on to a hundred and ten after it rose by itself.
        u8 sleep_counter = 0;
        // ServerPlayer.respawnConfig: where it comes back to - the bed it last lay down in, or
        // where a command said (`forced`: whatever stands there).
        struct Respawn {
            bool set = false, forced = false;
            proto::BlockPos pos{};
            float yaw = 0, pitch = 0;
            u8 dimension = 0;  // which the place is in (RespawnData.dimension), by its index
        } respawn;
        bool respawn_waiting = false;  // it asked to come back, and the chunks of that place are on their way
        bool refused_rules = false;    // it asked for the screen of the game rules, and may not: the log has said so
        SpawnSearch spawn_search;      // ...of a place about the world's spawn: how far it has looked (find_spawn_place)
        // ServerPlayer.seenCredits (kept in its file) and wonGame: it went into the end's portal home for the first
        // time - out of the level, and its client shows the credits until it asks to come back (`respawn_whole`:
        // PlayerList.respawn(player, keepAllPlayerData = true, ...), which is asked again until its place is there).
        bool seen_credits = false, won_game = false, respawn_whole = false;
        // When it was put at the end of the list of who is online (PlayerList.players: it joined, it came back from
        // death): the order of `/list`, which a game's rows do not keep and a player in another dimension has too.
        u64 listed_ns = 0;
        // It was sent on from the dimension its respawn place was in and is no more (Arrival::kSpawn): "your bed
        // was missing" is still to be said, where it comes back (TeleportTransition.missingRespawnBlock).
        bool no_respawn_block = false;
        // ServerPlayer.isChangingDimension: it came from another dimension and its client has not confirmed where
        // it was put - nothing hurts it until then (isInvulnerableTo; handleAcceptTeleportPacket ends it).
        bool changing_dimension = false;
        // When it last came back from death, by the loops and by the passes over the entities (kNever: not in this visit).
        // Whoever it had hurt has forgotten it by then: LivingEntity.baseTick drops an attacker that it finds dead, and a
        // player is that for some ticks first (Game::last_hurt_by_mob).
        u64 back_tick = kNever, back_pass = kNever;
        // ServerPlayer.shoulderEntityLeft, shoulderEntityRight: who sits there, as the whole of its tag with its `id` - a
        // compound -; empty: nobody (server/mobs/shoulders.cpp). `voice`: it is a parrot that is not silent. What of them is
        // shown is the entity table's (entity::Cold::shoulder_parrot). `shouldered`: there is one; `shouldered_at` is
        // timeEntitySatOnShoulder, a game time.
        struct Shoulder {
            std::vector<u8> tag;
            bool voice = false;
        } shoulders[2];
        bool shouldered = false;
        i64 shouldered_at = 0;
        // ---- what is kept of what it did (server/records/records.hpp), whatever becomes of its body.
        Records records;
        packs::Parts packs_told;  // what its client was last told of the packs (Packs::tell_some)
        // ...and what it is in the middle of, of which a trigger asks how far it went (Game::Tracks: server/records/tracks.hpp).
        Deeds deeds;
        // The triggers something of its advancements still listens to: a bit a trigger::Trigger (Game::Criteria::heard). Written
        // where what listens is (server/records/advancements.cpp).
        u64 listens = 0;
        // ServerPlayer.lastDeathLocation: where it died last, for its client's recovery compass.
        bool has_death_pos = false;
        proto::BlockPos death_pos{};
        u8 death_dimension = 0;
    };
    // ---- a player between two dimensions (server/travel.cpp; docs/conventions/dimensions.md, "What crosses").
    // What of it no file holds, on its way to the game it goes to: the Player as it was - moved, without a
    // stack (item::Patches is a thread's: its inventory is in the file, and comes out of it there) - and what
    // the tables beside it held.
    struct WaitingLine {
        std::string line;
        std::shared_ptr<const chat::SignedArguments> signing;  // cmd::Source's
        u64 until_ms = 0;                                      // Packs::Line's
    };
    struct RewardOwed {  // (rewards_owed_)
        entity::Handle who;
        u16 advancement;
        bool announced;    // who has made what is said already: of one that a command brought, whose function comes behind it
        u32 call = kNone;  // ...or no reward: a function that an enchantment runs, by its place in Enchants::calls
    };
    struct Crossing final : Parcel {
        Player player;
        // Its connection's: the view it asked for, what its client was sent of the chat, what of that it
        // shows, how fast it takes chunks (PlayerChunkSender: the connection's, whatever level it is in).
        i32 view = 0;
        chat::Carried chat;
        u8 chat_visibility = 0;
        float chunks_desired = 0, chunks_quota = 0;
        i32 chunks_unacked = 0, chunks_max_unacked = 1;
        u32 menu_state = 0;  // InventoryMenu.stateId: the same menu's, which its client counts along
        // Its entity's, which the same ServerPlayer keeps in vanilla and a file does not: the flags and the
        // pose its viewers are shown, what its client chose, what a hit left behind - and which of its
        // synchronized data and of its attributes nobody was told yet (a change of its last loop there).
        u8 shared_flags = 0, pose = 0, skin_parts = 0, main_hand = 0;
        u64 data_dirty = 0;
        u64 attributes_to_sync = 0;
        entity::Vitals vitals;
        // The modifiers of its attributes that no file keeps (addTransientModifier: of what it wears, of a sprint).
        struct Transient {
            u8 attribute, operation;
            double amount;
            std::string id;
        };
        std::vector<Transient> transients;
        u64 age = 0;  // the entity ticks it has had (Entity.tickCount)
        // Entity.moveDist and nextStep, whether it is in water, lastCrystalSoundPlayTick and crystalSoundIntensity: it goes on
        // walking where it left off.
        float move_dist = 0, next_step = 1;
        bool in_water = false, came_down = false;  // (Entity.isInWater, verticalCollisionBelow)
        i32 chimed = 0;
        float chime = 0;
        // LivingEntity.activeLocationDependentEnchantments and lastPos (Mover::quick, boots_at).
        u8 quick = 0;
        i32 boots_at[3] = {0, 0, 0};
        std::vector<u64> at_work;  // ...and of data packs' (Enchants::AtWork, each as one number)
        // Entity.portalProcess, which the same ServerPlayer keeps through a change of level: the kind of portal
        // it left by + 1 (0: none), and how long it had been in it (the cooldown is in its file).
        u8 portal = 0;
        i32 portal_time = 0;
        Player::Use used;                  // (Departure::used)
        std::vector<WaitingLine> waiting;  // what it typed behind a `/reload` (Packs::send_along)
        std::vector<RewardOwed> rewards;   // ...and what its advancements give it yet, by the numbers of the tables they are of
        // The three counts of the game it left, as they were: every count of ticks the Player holds is moved
        // by the difference to the counts of the game it arrives in (rebase).
        u64 tick = 0, time = 0, entity_tick = 0;
    };
    // Somebody who goes to another dimension: marked where that was decided (a command, a respawn), taken out
    // of this world where the loop ends (leave_marked) - as it then is.
    struct Departure {
        entity::Handle who = 0;
        u32 to = 0;  // the owner it goes to
        Arrival arrival;
        base::ByteBuf before;       // framed packets of its leaving this level: behind `respawn` and the permission level
        base::ByteBuf after;        // framed packets its client is to have behind what its arrival sends
        Strays early;               // what its connection sent behind the mark, in this loop: read where it arrives
        std::vector<BarSeen> bars;  // the bars of /bossbar its client has: Traveller::bars
        Player::Use used;           // what it was using as it was taken out (none: item 0), which it stops where it arrives
        std::vector<u8> vehicle;    // what it rides and has with it (Arrival::carries): PlayerData::vehicle
    };
    // PlayerChatMessage: whose it is, what was typed, and - where a command made something else of it (the selectors in a
    // /say) - what is shown instead (unsignedContent); and what says that its player said it, if its client signed it.
    struct ChatMessage {
        Uuid sender;  // all zero: nobody's (PlayerChatMessage.system), which travels as disguised_chat
        std::string content;
        bool decorated = false;
        text::Text shown;
        std::shared_ptr<const chat::Signed> proof;
        bool system() const { return sender == Uuid{}; }
    };
    // The hub wants a player of this game out (MailKind::kKick): by its connection - its seat may
    // be another's by the time this is read.
    struct HubKick {
        ConnId conn;
        std::string reason;
    };
    // A record of the hub's mail, as it came: one that is for one player (MailKind::kFor), or one of what
    // everyone hears that is owed to who arrives in this loop.
    struct HubWord {
        MailKind kind;
        std::vector<u8> bytes;
    };
    // ...and one that was taken out: its connection's Route is posted, and its traveller waits here for the
    // reactor's word that the connection is the other game's (InKind::Routed) - what the connection sent until
    // then goes along (strays).
    struct Departed {
        std::unique_ptr<Traveller> traveller;
        Travel travel{};  // where to, and what this game had heard and said of what everyone hears when it left
        bool routed = false;
        bool late = false;  // ...and the loop it left in ended before that
        // The hub's, that came for it meanwhile - a kick, something it had not heard: back to the hub, behind
        // the traveller, which says them to the game that has it then.
        std::vector<HubWord> held;
    };
    // Level.blockEvent: (b0, b1) for the block at a position, sent to who is near after the
    // tracker (ServerLevel.runBlockEvents).
    struct BlockEventData {
        i32 x, y, z;
        u8 b0, b1;
        u32 block;  // the block it was asked of: it is run only if that is still there
    };
    // CollectingNeighborUpdater.NeighborUpdates: one of the things a block change makes its
    // neighbours do, waiting for its turn (server/blocks/block_updates.cpp).
    struct NeighborUpdate {
        enum Kind : u8 { kShape, kSimple, kFull, kMulti };
        u8 kind;
        u8 dir;                // kShape: where the block that changed lies from `pos`; kMulti: the side that is skipped, kNoSide
        u8 next;               // kMulti: how many of NeighborUpdater.UPDATE_ORDER are done
        bool moved;            // kFull: movedByPiston
        u16 state;             // kShape: the neighbour's state; kFull: the state that is told
        u16 block;             // the block that changed (kSimple, kFull, kMulti)
        proto::BlockPos pos;   // who is told (kMulti: around which the six are)
        proto::BlockPos from;  // kShape: where the neighbour is
        u32 flags;
        i32 limit;
    };
    static constexpr u8 kNoSide = 0xFF;
    // InteractionResult, of a block that was clicked: nothing for it (the item has the click),
    // done (the client swung its arm itself), or done where only the server knows it was (the
    // player is shown its own arm swing).
    // (kConsume: the click is taken and no arm swings.)
    enum class Used : u8 { kPass, kSuccess, kSuccessServer, kFail, kConsume };

    // PlayerChunkSender: the chunks of a player's view that are ready and have not gone out yet,
    // and how fast its client takes them. `bits` is a window over the view: a bit per chunk of
    // [x0, x0 + side) x [z0, z0 + side), side = 2 * (view distance + 1) + 1.
    struct ChunkSender {
        static constexpr u32 kMaxSide = 2 * (32 + 1) + 1;  // a view distance is at most 32
        static constexpr u32 kWords = (kMaxSide * kMaxSide + 63) / 64;
        float desired = 9.0f;   // desiredChunksPerTick: START_CHUNKS_PER_TICK until the client says
        float quota = 0.0f;     // batchQuota
        i32 unacked = 0;        // unacknowledgedBatches...
        i32 max_unacked = 1;    // ...and how many there may be: one until the first is acknowledged
        bool has_view = false;  // a view has been applied (ChunkTrackingView.EMPTY before)
        u32 pending = 0;        // bits set
        i32 x0 = 0, z0 = 0;
        u32 side = 0;
        u64 bits[kWords] = {};
        bool test(i32 cx, i32 cz) const {
            const u32 dx = static_cast<u32>(cx - x0), dz = static_cast<u32>(cz - z0);
            return dx < side && dz < side && ((bits[(dz * side + dx) >> 6] >> ((dz * side + dx) & 63)) & 1);
        }
    };
    // A block entity's handle (world::BlockEntityRef::data) with this bit names an entry of
    // opaque_: one that came with an imported world or out of generation and is kept as the tag it
    // was (server/save/persist.cpp, keep_opaque).
    static constexpr u32 kOpaqueBlockEntity = 1u << 31;
    // ---- a block entity out of the tag vanilla saves it as (server/save/saved_tags.cpp)
    enum class Loaded : u8 {
        kOk,
        kNone,     // no block entity there that a tag could be loaded into
        kRefused,  // the tag asks for what this server cannot do: `why` says what, nothing was changed
    };
    // BlockEntity.loadWithComponents, or - without components - loadCustomOnly: what the chest,
    // barrel or furnace at `pos` holds becomes what `tag` says. `changed`: it is not what it was.
    Loaded load_block_entity(proto::BlockPos pos, nbt::Tag tag, bool with_components, bool& changed, std::string& why);
    // Could a block entity of `block` be loaded from `tag`? (Asked before anything is changed.)
    static bool can_load_block_entity(u32 block, nbt::Tag tag, std::string& why);
    // A block entity that was kept as its tag, now that its chunk is here: a chest, a barrel or
    // a furnace of it, if the tag is one this server can act on. False: it stays a tag.
    bool adopt_kept_block_entity(proto::BlockPos pos, world::BlockState state, u32 type, std::span<const u8> tag);
    // BlockItem.place, after the block: what the stack's components make of the block and of
    // its block entity (updateBlockStateFromTag, updateCustomBlockEntityTag, updateBlockEntityComponents).
    void apply_item_to_block(proto::BlockPos pos, const ItemStack& stack, u32 placer);
    // ...and whether this server can do that for `stack` on `block` (a loot table it cannot roll).
    static bool can_apply_item_to_block(u32 block, const ItemStack& stack);
    u32 keep_tag(std::span<const u8> tag);  // an entry of opaque_ with these bytes; kNone for none
    // The handle of a block entity that is kept as its tag: kOpaqueBlockEntity and an entry of
    // opaque_, which is there whatever the tag is - one that generation only knew to be there has
    // none (the potent sulfur of a spring), and its entry is of no bytes.
    u32 keep_opaque(std::span<const u8> tag);
    u32 keep_bytes(std::span<const u8> tag);  // an entry of opaque_ with these bytes, always
    void drop_kept(u32& keep);
    // What is kept beside a chest or a furnace (its CustomName, lock, components...): the entry
    // `name` of it, a view into `doc`.
    nbt::Tag kept_entry(u32 keep, std::string_view name, nbt::Doc& doc) const;
    // BaseContainerBlockEntity.canOpen: does what the player holds open the lock, if there is one?
    bool unlocks(u32 keep, const ItemStack& held) const;
    bool has_lock(u32 keep) const;
    // The entry of opaque_ beside a block entity whose block is of this kind (kNone: none), and how many bytes that is.
    u32 kept_of(const world::BlockEntityRef& ref, u32 kind) const;
    u32 kept_bytes(const world::BlockEntityRef& ref, u32 kind) const;
    // sendChestLockedNotifications: "<name> is locked!" over the hotbar, and the rattle.
    void chest_locked(u32 pi, double x, double y, double z, const text::Text& name);

    void drain(u32 ri);
    void on_record(u32 ri, const net::InHeader& h, const u8* payload, u32 plen);
    // ---- the hub's mail (server/mail.hpp), and who comes by it (server/travel.hpp)
    void read_mail();
    void admit_arrivals();
    bool newcomer_waits(Traveller& t);
    void admit(Traveller& t);
    void prepare_tracker();
    void tell_shown();
    void wait_to_respawn(u32 pi);
    void run_waiting_respawns();
    void turn_away(const Traveller& t, std::string_view key);  // (as kick()'s; none: without a word)
    void finish_join(const Traveller& t, JoinInfo& j, PlayerData* saved);
    void begin_at_spawn(PlayerData& d, const std::string& name, const Placed& at);
    void run_strays(ConnId conn, const Strays& strays);
    void run_hub_kicks();
    void run_hub_words();
    void say(MailKind kind, std::span<const u8> head, std::span<const u8> tail = {});
    void say_to(u32 pi, MailKind kind, std::span<const u8> record);
    void tell_one(u32 pi, const Tell& tell, std::span<const u8> frame);
    void chat_one(u32 pi);
    void tell_tab(u32 pi, const Traveller& t);
    // ---- one way in: what a join, an arrival from another dimension and a respawn share.
    // The row of a player that is this game's from here on - its entity, the columns beside it. `body`: it
    // stands in the world (else: flag::kGone, as one that died and waits to come back).
    u32 seat_player(Player&& made, u32 seat, double x, double y, double z, float yaw, float pitch, i32 view, u8 chat_visibility,
                    bool body);
    // What its file says of it (ServerPlayer.load): `joining` - a new ServerPlayer that reads it; else the one
    // that was in another dimension, which has in its Player what the file says twice.
    void take_saved(u32 pi, PlayerData& saved, bool joining);
    void send_level_info(u32 pi);                                                           // PlayerList.sendLevelInfo
    void fill_respawn(proto::cb::Respawn& packet, const Player& p, u8 data_to_keep) const;  // createCommonSpawnInfo
    // ---- who goes to another dimension (server/travel.cpp)
    // A player is to leave for `dimension` when this loop ends. False: it is marked already, it is dead, or the
    // game of that dimension stands - nothing was marked.
    bool mark_leaving(u32 pi, u32 dimension, const Arrival& arrival);
    Arrival exact_arrival(u32 pi, double x, double y, double z, u32 relatives, float yaw, float pitch) const;
    void take_spectators(entity::Handle watched, u32 dimension, const Arrival& arrival);
    void drop_camera(u32 pi);
    // What another game says that is no command's (server/note.hpp): this loop's, run behind the console's lines.
    void send_note(const Note& note, std::span<const u8> tail);
    void run_notes(bool stopping = false);
    void on_pull(Note note);
    void owner_died(Uuid who);
    void map_watched(const Note& note, std::span<const u8> tail);
    void map_part(const Note& note, std::span<const u8> tail);
    void map_banner(const Note& note, std::span<const u8> tail);
    std::vector<std::vector<u8>> notes_in_;
    void take_out(u32 pi, Departure& d);
    Departure* departure_of(u32 pi);
    bool game_stands(u32 dimension);
    void watch_games();
    void leave_marked();
    void leave(u32 pi, Departure& d);
    std::unique_ptr<Traveller> pack_traveller(u32 pi, Departure& d);
    void finish_departures();
    void read_ahead(u32 ri);
    bool departed_record(u32 ri, const net::InHeader& h, const u8* payload, u32 plen);
    void arrive(Traveller& t);
    void settle(Traveller& t);
    u32 unpack_traveller(Traveller& t, Crossing& c, PlayerData& data);
    void rebase(Player& p, const Crossing& c) const;
    void fill_player_data(u32 pi, PlayerData& d, bool pearls);
    void drop_player_row(u32 pi);
    // Player.remove(CHANGED_DIMENSION): its menus are taken away, and what they held goes back into its inventory.
    void close_menus_to_leave(u32 pi);
    // A loop of a game that stands or sprints begins when the hub says so (server/hub.hpp, "conducting").
    void await_begin(u64 due_ns);
    // The safe places of this game's loop, where a command may run and so may another game's (server/floor.hpp): between two
    // loops - whatever it waits for there -, behind a loop's packets, and where the console's lines are run. One that is led has
    // the first alone: what another game does here in a loop is then there behind that loop's own, on every run.
    void rest(u64 until_ns);
    void listen() {
        if (floor_.asked() && !led_) floor_.listen();
    }
    static bool take_finished(void* game, u64 until_ns);
    bool unsettled();
    void stop_with_the_hub();
    // What the server is set to (server/setting.hpp): this game has changed its copy, and says so;
    // and the hub's word of a change, here or elsewhere.
    void tell_hub(Setting setting, i64 value);
    void tell_hub(Setting setting, std::span<const u8> value, Uuid key = {});
    void hear_setting(std::span<const u8> record);
    void hear_whitelist(std::span<const u8> value);
    void hear_number(Setting setting, i64 value);
    // The game rules by their rows (server/game_rules.hpp): for /gamerule and the hub's word. Whoever goes by one reads its
    // field.
    struct RuleField {
        bool Game::* flag = nullptr;
        i32 Game::* number = nullptr;
    };
    static const RuleField kRuleFields[];
    i32 game_rule(u32 rule) const;
    void put_game_rule(u32 rule, i32 value);
    void tell_game_rule(u32 pi, Setting setting);
    void send_game_rules(u32 pi);  // ...and for the screen an operator's client has of them
    void on_set_game_rules(u32 pi, proto::sb::SetGameRule s);
    void refuse_game_rules(u32 pi, const char* what);
    void pace_changed(Pace::Told told);
    // What is kept of a player (server/save/player_data.hpp): the hub reads it before the player joins,
    // and is handed it when the player leaves and every autosave-seconds while it stays.
    bool keeps_players() const { return !info_.player_dir.empty(); }
    bool keeps_world() const { return !info_.dir.empty() && info_.writes; }  // (elaine.json: saving.world)
    std::unique_ptr<Bytes> save_player(u32 pi);
    void autosave_players();
    // ---- /save-all, /save-off (server/commands/saving.cpp)
    struct Saves {
        struct Asked {
            u32 id;
            cmd::Source source;  // who is told when it is done
        };
        // One that is under way: all that is this game's goes to those who write it, and then to the disk.
        struct One {
            std::vector<SaveWord> words;  // the lines it answers
            std::vector<Uuid> players;    // whose files wait for what they rode (vehicle_let_go)
            bool flush = false;           // one of the words waits for the disk
            bool poi = false;             // the points of interest are written as they are now
            bool handed = false;          // nothing of it is this game's any more
            u64 chunks = 0, files = 0;    // what the disk has to have: ChunkStore::flush, Files::written
            u32 failures = 0;             // how many writes had gone wrong before it (saves_failed)
        };
        u32 ids = 0;
        std::vector<Asked> asked;       // of this game's lines, those that are not answered yet
        std::vector<SaveWord> waiting;  // the hub's words: to be begun in this loop
        std::vector<One> running;
    };
    void hear_save(MailKind kind, const SaveWord& word);
    void begin_saves();
    void tend_saves();
    bool tend_save(Saves::One& save);
    void stop_saves();
    // One is under way: a later loop has to go on with it, whoever is on or not.
    bool saving() const { return !saves_.waiting.empty() || !saves_.running.empty(); }
    u32 saves_failed() { return world_.store().failures() + files_.failures(); }
    // Are this level's own files written as their turns come: not while saving is off (`/save-off`), but for a save somebody
    // asked for.
    bool writes_level() const { return LIKELY(autosave_) || !saves_.running.empty(); }
    void mail_player(u32 pi);  // ...one of them, now
    // What one player rides is in that player's file and else in its chunk's bytes: which, and how it goes from the one to the
    // other (docs/conventions/riding.md, "Death, chunks, dimensions").
    bool file_has_vehicle(u32 pi);
    void keep_vehicles();
    bool vehicle_let_go(u32 pi);
    // ServerPlayer.loadAndSpawnParentVehicle
    void bring_vehicle(u32 pi, std::span<const u8> kept, const Placed* at = nullptr, i64 ahead = 0);
    u32 make_vehicle(u32 pi, std::span<const u8> kept, const Placed* at, i64 ahead, Uuid& attach);
    void on_leave(u32 ri, const net::InHeader& h);
    void on_packet(u32 pi, const u8* body, u32 n);
    void kick_malformed(u32 pi, u32 id);  // a packet of it, with this id, does not decode
    // ...or does, and vanilla's handler of it throws (ServerCommonPacketListenerImpl.onPacketError: since 26.4 its client is told
    // "Network Protocol Error"; before, it was a line in the log). For who may be out by it: nothing of the player after this.
    void kick_failed(u32 pi);
    // A packet of a player of this game, from its port or out of what was kept for it: on_packet - but of one that
    // is marked to go to another dimension, kept to be read where it arrives (server/travel.cpp).
    void take_packet(u32 pi, const u8* body, u32 n) {
        if (UNLIKELY(dirty_[pi] & kLeaving)) return keep_for_arrival(pi, body, n);
        set_acting(pi);
        on_packet(pi, body, n);
        set_acting(kNone);
        if (owes_rewards()) give_owed_rewards();  // (ahead of the next packet, as whatever this one did)
    }
    // Whose packet is being handled (kNone: nobody's). What it has everyone near hear and see is counted (may_be_loud); what it
    // makes and changes that has a size is this player's to pay for when it is copied to those who look (entity/purses.hpp).
    void set_acting(u32 pi) {
        acting_ = pi;
        set_payer(pi == kNone ? 0 : ents_.handle(pi));
    }
    void set_payer(entity::Handle who) {
        pays_ = who;
        tracker_.set_acting(who);
        world_.set_acting(who);
    }
    // What a client does is heard and seen by everyone near in packets of their own: a block that breaks in a creative
    // hand, a blow, a chestplate put on, the first crack of a block. Four bytes ask for one, and nothing of vanilla's
    // throttles them. So a client has so many of them in hand - sounds, level events, particles, cracks: what is only to be heard
    // and seen - and so many more with every tick; beyond that its packets do what they do unheard. An unmodified one is far from
    // it: some eighty when a second of its clicks comes in one loop, five hundred when it cuts the vine that as many hang from
    // (Block.updateOrDestroy, "updateLimit" from 512 down). What a command does is not counted, typed or on a sign that is
    // clicked - a /fill that destroys is an operator's doing (run_command) -, nor what a tick does later of what it set off: but
    // for the sounds that the components of a stack name, which its user has heard with every bite and every blow on a shield
    // (play_sound of an item::Sound).
    static constexpr u32 kLoudBurst = 1024, kLoudPerTick = 32;
    static constexpr u32 kLoudBytes = 32;  // what one is taken to be, where something of another size is counted with them
    // What a click on a sign that runs a command is taken to be: whatever that command is. A key that is held down clicks every
    // four ticks (Minecraft.startUseItem: "rightClickDelay = 4"); five seconds of that, brought at once, are 400.
    static constexpr u32 kLoudClick = 16;
    bool may_be_loud(u32 weight = 1) { return LIKELY(acting_ >= players_.size()) || count_loud(players_[acting_], weight); }
    bool count_loud(Player& p, u32 weight);
    u32 acting_ = kNone;  // the player whose packet is being handled, and no command of its
    entity::Handle pays_ = 0;
    void keep_for_arrival(u32 pi, const u8* body, u32 n);

    // ---- chunks: who sees which, what is loaded, what is saved (server/chunks.cpp)
    void apply_view(u32 pi, i32 cx, i32 cz, i32 distance);
    // What a packet does to a view is left to the end of the loop's packets, and done once.
    void view_behind(u32 pi) { dirty_[pi] |= kViewBehind, views_behind_ = true; }
    void view_follows(u32 pi);
    bool asks_for_chunks(u32 pi) const;
    void view_asks_again(u32 pi);
    void update_views();
    bool views_behind_ = false;  // somebody's is (kViewBehind)
    bool reading_ = false;       // packets are being acted on (drain, run_strays)
    void forget_view(i32 cx, i32 cz, i32 distance);
    void chunk_ready(world::Chunk& c);
    void send_chunks();
    void on_chunk_batch_received(u32 pi, float desired);
    bool chunk_tracked(u32 pi, i32 cx, i32 cz) const;
    void pump_chunks(u64 tick_start_ns);
    // What the chunks hold of the game's that have come since this was last called (world_.adopted()): block entities, entities.
    void read_adopted();
    // ...of those their block entities alone, now. **Whoever brings a chunk himself** (world_.load, world_.ticking) - a line,
    // which goes on with it in the same breath - calls this behind it, or pump_chunks(0): else a chest in it is none until the
    // next loop. (Two that take no part in that look after it themselves: set_block, which takes one away, and make_missing.)
    void read_brought();
    bool read_brought(world::Chunk& c);  // false: they are being read at this moment
    void post_process_chunks();
    void tend_chunks();
    void save_chunk(world::Chunk& c, bool leaving);
    void save_world();
    void collect_entities(bool all);

    // ---- what a chunk holds of the game's, as bytes (server/save/persist.cpp)
    void write_block_entities(const world::Chunk& c, base::ByteBuf& out) const;
    void write_entities(u64 chunk_key, base::ByteBuf& out);
    // What rides nothing, with everybody who sits on it and on those: kept, sent and taken out of the world as one.
    void group_of(u32 slot, std::vector<u32>& out) const;  // ...it, then they, each behind what it sits on; no players
    void write_group(u32 slot, base::ByteBuf& out);
    std::vector<u32> seats_in(const std::vector<u32>& all) const;  // ...of each, whom of them it sits on: by its place among them
    void write_group(const std::vector<u32>& all, const std::vector<u32>& on, base::ByteBuf& out);
    bool read_group(proto::Reader& r, const record::Of& of, const Placed* at, u32& slot, i64 ahead = 0);
    void take_group(u32 slot);
    u32 only_player_on(u32 slot);
    std::vector<u32> aboard_;  // (only_player_on, file_has_vehicle, shot_outside_owner: for a moment)
    // One of them alone: these two are write_group's and read_group's.
    void write_entity(u32 slot, base::ByteBuf& out);
    bool read_entity(proto::Reader& r, const record::Of& of, const Placed* at, u32& slot, i64 ahead = 0);
    record::Unread* unread_ = nullptr;  // where read_entity says what it could not read, of a chunk's
    bool twin_read_ = false;            // ...the last that was read is in this world already: passed over
    void read_block_entities(world::Chunk& c, std::span<const u8> bytes);
    void read_made_block_entities(world::Chunk& c, std::span<const u8> bytes);
    void read_entities(world::Chunk& c, std::span<const u8> bytes);
    void drop_block_entities(world::Chunk& c);
    void take_block_entity_away(proto::BlockPos pos);
    void free_block_entity(u32 kind, u32 data);
    // LevelChunk.getBlockEntity(pos, EntityCreationType.IMMEDIATE), which is how vanilla asks for nearly every one: where a block
    // that has one stands without - in the layers of a flat world, which are laid by the thousand and have none, and in a chunk
    // that came without it - one is made as its block makes it. (`world_.block_entity` answers what is there.)
    // **What it makes may move every Chest, Furnace, Gadget and BlockEntityRef there is**: it is asked ahead of any reference to
    // one, or where a block may be set as well.
    // **Who only looks makes nothing**: one that is missing is one that holds nothing, and is read as that (kNoStacks).
    const world::BlockEntityRef* block_entity_at(proto::BlockPos pos) {
        const world::BlockEntityRef* const there = world_.block_entity(pos.x, pos.y, pos.z);
        return LIKELY(there != nullptr) || !make_missing(pos) ? there : world_.block_entity(pos.x, pos.y, pos.z);
    }
    bool make_missing(proto::BlockPos pos);
    // EntityBlock.newBlockEntity, of a block that stands and has none. False: this server has no class for it.
    bool new_block_entity(proto::BlockPos pos, const world::BlockInfo& info);
    u32 new_chest(proto::BlockPos pos);
    u32 new_furnace(proto::BlockPos pos, item::Cooker type);
    // AbstractFurnaceBlockEntity's recipeType, by the type of the block entity.
    static item::Cooker cooker_of(u32 block_entity_type);
    void keepalives(u64 now);
    static constexpr u64 kKeepAliveEveryNs = 15 * base::kNsPerSec;  // ...and so long a client has to answer one
    // ServerPlayer.resetLastActionTime: the player did something (what each packet's handler counts as such is
    // vanilla's); player-idle-timeout is counted from here. (The time the tick began, not the clock's now: a
    // movement packet is one of these, and a minute is not measured to the millisecond.)
    void acted(u32 pi) { players_[pi].last_action_ms = tick_ms_; }
    void kick_idle();
    u64 flush();                              // returns the bytes handed to the reactors
    void kick(u32 pi, std::string_view key);  // ...of the client's language file
    // It is told to go, and what it sends is nobody's from here on; but it is in the world, for whoever counts or names the
    // players, until this loop comes to its connection (let_go).
    void kick(u32 pi, const text::Text& reason);
    void tell_to_go(u32 pi, const text::Text& reason);
    void let_go();
    void remove_player(u32 pi);
    void post(u32 ri, const net::OutMsg& m);
    void init_titles();

    // ---- the player as an entity (server/players.cpp)
    void on_move(u32 pi, const proto::sb::MovePlayer& m, bool has_pos, bool has_rot, bool body = true);
    void on_accept_teleport(u32 pi, const proto::sb::AcceptTeleportation& a);
    void on_player_command(u32 pi, const proto::sb::PlayerCommand& c);
    void on_client_information(u32 pi, const proto::sb::ClientInformation& info);
    void tick_players();
    void update_swimming(u32 pi);
    void update_pose(u32 pi);
    bool fits(u32 pi, float height);
    world::Aabb touch_area(u32 pi) const;  // Player.aiStep: where the items, the arrows and the orbs lie that it touches

    // ---- the inventory (server/items/inventory_actions.cpp)
    void on_creative_slot(u32 pi, i32 slot, ItemStack stack, bool unsupported);
    // ---- heavy stacks (item::kHeavyPatchBytes): what one client may make the server read and hold
    static constexpr u32 kHeavyInflowLimit = 4u << 20;     // bytes of components a client may send in a burst...
    static constexpr u32 kHeavyInflowPerTick = 64u << 10;  // ...and what a tick forgives: 1.25 MiB a second
    // What a player may come to carry of them by creative slots, /give and picking up. (Out of
    // a chest somebody else filled it can be more: a stack is never lost to this.)
    static constexpr u64 kHeavyCarried = 8u << 20;
    bool admit_heavy(Player& p, u32 bytes);  // the client sends so many bytes of a stack: within what it may?
    static u64 carried_heavy(const Player& p);
    static bool may_carry(const Player& p, const ItemStack& stack, u32 stacks = 1) {
        const u32 heavy = item::heavy_bytes(stack);
        return LIKELY(!heavy) || carried_heavy(p) + static_cast<u64>(heavy) * stacks <= kHeavyCarried;
    }
    // What block entities show (a sign's text, the stacks on a shelf) goes to everyone who sees them whenever they change,
    // and one click changes it: whoever that was pays for the copies, as for those of a name or a stack (entity/purses.hpp) -
    // with the block's own update for a tag of up to a kilobyte, which a sign written full by a client's own editor is within.
    // Others, and all of one whose purse is empty, are owed.
    void tell_block_entity(proto::BlockPos at);
    void owe_tag(world::BlockEntityTag& t, proto::BlockPos at, u32 seat = kNone);
    void owe_cut_tags(u32 pi, world::Chunk& c);
    void tag_goes(proto::BlockPos at);
    void write_shown(const proto::cb::BlockEntityData& shows);
    i64 tell_owed_tag(entity::Purses::Debt& d, i64 most);
    void settle_debts();
    void on_container_click(u32 pi, const proto::sb::ContainerClick& c);
    void on_container_close(u32 pi);
    void on_container_slot_state(u32 pi, const proto::sb::ContainerSlotStateChanged& s);
    // What a stack is used for copies its components: into the block entity or the mob it makes, into the stack a crafting grid
    // makes of it. A packet of twenty bytes may so copy a mebibyte, to be kept - and the next one another. So a client may have
    // that many copied at once, and that many more with every tick; what is beyond is not done. (A held button places one
    // block in four ticks: stacks of half a mebibyte, for ever; a shulker box of enchanted gear is two kilobytes.)
    static constexpr u64 kCopiedAtOnce = 16u << 20, kCopiedPerTick = 128u << 10;
    // What a menu makes is copied and not read, and made anew with every change of what it is made of: it counts for an
    // eighth. (An anvil makes its result once for each letter of a name: fifty of them, for a box of 700 KiB, are 34 MiB in
    // as long as it takes to type them. That is the most an honest client brings: to dye the same box is two, and the
    // shift-click that copies a full book eight times over is three.)
    static constexpr u64 kMadeShare = 8;
    bool admit_copy(Player& p, u64 bytes) { return LIKELY(bytes == 0) || count_copy(p, bytes); }
    bool count_copy(Player& p, u64 bytes);
    void pay_copy(Player& p, u64 bytes);
    bool may_use(u32 pi, const ItemStack& held);
    // One purse for all dispensers of a dimension, and what is paid is paid for what is done: it is asked behind everything that
    // refuses for nothing, and whoever has paid is `kDone` or `kStopped`, never `kFailed` - one shot pays once.
    bool dispenser_may_use(const ItemStack& held);
    bool dispensers_may(u64 bytes);
    void dispensers_take_back(const ItemStack& held);
    bool crafters_look_long_ = false;  // Menu::looks_long, of the crafters of this dimension: they pay out of the same purse
    u64 dispensed_bytes_ = 0, dispensed_tick_ = 0;  // Player::copied and copied_tick, of all dispensers here
    // ...a click on this slot of the open menu (a button, a name: -1), which is paid for with its effects (Menu::worked).
    bool may_work(Player& p, i32 slot) {
        return LIKELY(p.menu.at_work(slot, containers(p)) == 0 && !p.menu.looks_long()) || count_copy(p, 0);
    }
    // What a client is told of a menu because of what it sent (server/items/inventory_actions.cpp). Vanilla answers each packet:
    // a click on an older state of the menu with all of it, and a client that lags sends a second of them at once. What counts
    // for its client is the last answer; so the first packet of a loop is answered at once, and the rest of them together, at its
    // end. And of heavy stacks a client is told so much at once, so much more with every tick, and the rest later.
    static constexpr u64 kMenuAtOnce = 16u << 20, kMenuPerTick = 128u << 10;  // (8 MiB: the most it may come to carry)
    bool menu_in_time(Player& p);                                             // it has not been told more than that
    void owe_menu(u32 pi);       // all of the one that is open is to be told, when the loop ends or later
    bool tells_menu(u32 pi);     // what changed may go out now; else it does with sync_menus, in this loop or a later one
    void tell_menu(u32 pi);      // broadcastChanges
    void tell_own_menu(u32 pi);  // ...of the player's own, whichever is open
    void send_menu(u32 pi);      // sendAllDataToRemote, of a menu that opens
    void resend_menu(u32 pi);    // ...and of one that is open: broadcastFullState
    // The menus without a block entity: server/blocks/stations.cpp.
    static constexpr u32 kStationCount = 5;
    void on_container_button(u32 pi, const proto::sb::ContainerButtonClick& c);
    static const char* station_title(u32 station);  // its block's CONTAINER_TITLE, a translation key
    static bool station_kind(u32 block_kind);
    static u32 station_block_kind(Menu::Kind menu);
    Used use_station(u32 pi, proto::BlockPos pos, u32 kind, u32 hand);
    void station_effect(u32 pi, const Effect& fx);
    void on_drop_key(u32 pi, bool all);
    void on_swap_hands(u32 pi);
    bool set_game_mode(u32 pi, GameType mode);
    void set_camera(u32 pi, u32 row, bool move = true, u32 part = kNone);
    void tick_camera(u32 pi);
    bool within_entity_reach(u32 pi, const world::Aabb& box, double buffer) const;
    bool within_entity_reach(u32 pi, u32 row, double buffer) const { return within_entity_reach(pi, box_of(row), buffer); }
    void on_spectator_action(u32 pi, const proto::sb::SpectatorAction& a);
    void on_teleport_to_entity(u32 pi, Uuid uuid);
    void jump_to_entity(u32 pi, Uuid uuid);
    void on_seeks(const Note& note, std::span<const u8> tail);
    void on_seen(const Note& note, std::span<const u8> tail);
    void run_waiting_jumps();
    bool jumps_wait_ = false;  // somebody's does (Player::jump_waits)
    // ItemStack.consume(1, player) of what a hand holds: one less, unless its holder has no end of them.
    void consume(u32 pi, u32 hand) {
        Player& p = players_[pi];
        if (p.instabuild()) return;
        ItemStack& stack = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!stack.empty()) stack.shrink(1);
        touch_inventory(pi);
    }
    // Player.blockInteractionRange / entityInteractionRange: the attribute - with what ServerPlayer
    // adds to it for a creative player, a modifier like any other (update_player_attributes).
    double block_reach(u32 pi) const { return ents_.attrs.value(ents_.slot[pi], entity::attr::kBlockInteractionRange); }
    double entity_reach(u32 pi) const { return ents_.attrs.value(ents_.slot[pi], entity::attr::kEntityInteractionRange); }
    void send_abilities(u32 pi);
    bool in_range_of_ground(u32 pi) const;
    void sync_menus();
    void sync_menu(u32 pi);  // ...of one whose menu something has touched
    void show_equipment(u32 pi, bool ticks = false);
    void apply_effects(u32 pi);
    void drop(u32 pi, ItemStack stack, bool thrown, bool predicted);
    void throw_velocity(u32 pi, double v[3]);
    void fake_item(u32 pi, ItemStack stack);
    void drop_at_feet(u32 pi, ItemStack stack);
    void on_punch(u32 pi);
    bool swing(u32 row, u32 hand, proto::Swing how, bool to_self);
    void swing_for_use(u32 pi, u32 hand, proto::Swing how, bool to_self);  // ServerPlayer.swingAndResetAttackStrength
    void show_owed_swing(u32 pi);
    void play_sound(u32 sound, double x, double y, double z);
    Containers containers(const Player& p);
    Menu::Ctx menu_ctx(u32 pi) {
        const Player& p = players_[pi];
        menu_world_.player = pi;
        return {p.instabuild(),
                effects_,
                containers(p),
                p.xp.level,
                &menu_world_,
                p.menu.kind() == Menu::Kind::kEnchantment ? enchanting_shelves(p.open_pos) : 0u,
                &p.records.recipes.client_of()};
    }
    // Something changed, or may have, in a player's inventory.
    void touch_inventory(u32 pi) { dirty_[pi] |= kMenuDirty | kEquipDirty; }
    u64 random() {  // xorshift64*: for what vanilla draws from an entity's RandomSource
        rng_ ^= rng_ >> 12;
        rng_ ^= rng_ << 25;
        rng_ ^= rng_ >> 27;
        return rng_ * 0x2545F4914F6CDD1Dull;
    }

    // ---- experience (server/entities/experience.cpp): a player's, and the orbs
    void give_experience_points(u32 pi, i32 points);
    void give_experience_levels(u32 pi, i32 levels);
    void set_experience_points(u32 pi, i32 points);
    void set_experience_levels(u32 pi, i32 levels);
    void level_up_sound(u32 pi, const LevelUp& heard);
    void send_experience(u32 pi);
    // What an ExperienceOrb has beyond its row of the entity table (where its value is): by entity slot.
    struct Orb {
        i32 count = 1;                 // ExperienceOrb.count: how many orbs of its value this one is
        i32 age = 0;                   // age: at 6000 it is gone
        u32 ticks = 0;                 // Entity.tickCount: every twentieth it looks for its like
        u32 cell = 0;                  // its place in its cell of orb_grid_
        entity::Handle following = 0;  // followingPlayer; 0: nobody
        i16 health = 5;                // health: what fire, lava and an explosion take of
        bool alive = false;
    };
    // `roughly`: the way they fly off, all but by a draw (awardWithDirection); null: whichever way is drawn.
    void award_experience(double x, double y, double z, i32 amount, const double* roughly = nullptr);
    bool merge_into_orb(double x, double y, double z, i32 value, i32 alike);
    void spawn_orb(double x, double y, double z, i32 value, i32 alike = 1, const double* roughly = nullptr);
    u32 add_orb(Uuid uuid, float yaw, double x, double y, double z, double vx, double vy, double vz, i32 value, i32 count,
                i32 age, i32 health);
    void remove_orb(u32 slot, bool told = false);
    void move_orb_cell(u32 slot, double old_x, double old_z);
    void unstuck_orb(u32 slot);
    u32 orb_follows(u32 slot, u32 row);
    void scan_orb_merges(u32 slot);
    void tick_orb(u32 slot, u32 row);
    bool hurt_orb(u32 row, const entity::DamageSource& source, float damage);
    void pick_up_orbs(u32 pi);
    void touch_orb(u32 pi, u32 slot);
    i32 repair_player_items(u32 pi, i32 amount);
    // ...and where it comes from: a block that breaks, a mob that dies, what a furnace has cooked.
    void pop_experience(proto::BlockPos pos, i32 amount);
    void drop_block_experience(world::BlockState state, proto::BlockPos pos, const ItemStack& tool, u32 by);
    i32 experience_reward(u32 row);
    i32 experience_of_type(u32 row);
    void drop_experience(u32 row, u32 killer);
    void furnace_used_recipe(Furnace& f, u32 recipe);
    void pop_furnace_experience(Furnace& f, double x, double y, double z, std::vector<RecipeNumber>* recipes = nullptr);

    // ---- what flies (server/entities/projectiles.cpp): an arrow, and what is thrown
    // Projectile's kinds here, by entity type (shot_kind): the classes whose tick this server runs.
    enum : u8 {
        kNoShot,
        kShotArrow,
        kShotSpectral,
        kShotSnowball,
        kShotEgg,
        kShotPearl,
        kShotBullet,
        kShotSmallFireball,
        kShotSplashPotion,
        kShotLingeringPotion,
        kShotExperienceBottle,
        kShotDragonFireball,
        kShotRocket,
        kShotTrident,           // server/entities/tridents.cpp
        kShotWindCharge,        // server/entities/wind_charges.cpp
        kShotBreezeWindCharge,  // ...
        kShotEye,               // server/entities/ender_eyes.cpp (an EyeOfEnder is no Projectile: it hits nothing)
        kShotHook,              // server/entities/fishing.cpp
        kShotLargeFireball,     // a ghast's (server/entities/wind_charges.cpp)
        kShotSpit,              // a llama's (server/mobs/mob_llama.cpp)
        kShotWitherSkull,       // a wither's (server/mobs/wither_skulls.cpp)
        kShotIceBall,           // a frostbite's, and anybody's: a ThrowableBallProjectile, as a snowball is
    };
    static constexpr u32 kShotKinds = kShotIceBall + 1;
    static constexpr u8 kNoBulletDir = 6, kNoBulletAxis = 3;
    enum : u8 { kPickupDisallowed, kPickupAllowed, kPickupCreativeOnly };  // AbstractArrow.Pickup, by ordinal
    static constexpr i32 kSpectralDuration = 200;                          // SpectralArrow.DEFAULT_DURATION
    // What a Projectile has beyond its row of the entity table - where the stack it is shown as (a snowball) or
    // picked up as (an arrow) is, and who shot it, as a handle: by entity slot.
    struct Shot {
        u8 kind = kNoShot;
        bool left_owner = false;          // Projectile.leftOwner: clear of who shot it - whom it cannot hit until then
        bool has_been_shot = false;       // hasBeenShot: it has had a tick
        bool has_owner = false;           // `owner_uuid` is somebody's
        u8 pickup = kPickupDisallowed;    // AbstractArrow.pickup
        u32 ticks = 0;                    // Entity.tickCount
        u32 index = 0;                    // its place in shot_slots_
        Uuid owner_uuid{};                // Projectile.owner (EntityReference: found again by this when it comes back)
        entity::Handle deflected_by = 0;  // lastDeflectedBy
        u32 met_part = kNone;             // whom shot_meets found last: which of a dragon's parts that is, if it is one
        phys::Arrow arrow;                // AbstractArrow: in the ground, shaking, for how long
        bool dealt_damage = false;        // ThrownTrident.dealtDamage: it has hit somebody, or lain there, and hits nobody more
        bool returned = false;          // ...and was heard to set out on its way back (clientSideReturnTridentTickCount: from 0)
        double base_damage = 2.0;       // AbstractArrow.baseDamage (ARROW_BASE_DAMAGE)
        i32 glow = kSpectralDuration;   // SpectralArrow.duration: for how many ticks what it hurt glows
        double old_pos[3] = {0, 0, 0};  // Entity.oldPosition: where it was as its tick began (where a pearl takes its owner)
        ItemStack weapon;               // AbstractArrow.firedFromWeapon
        // AbstractArrow.soundEvent: what is heard where it hits (a crossbow's has one of its own, and a trident, until it is in a
        // block); kNone: ARROW_HIT. And piercingIgnoreEntityIds, of one that pierces (its level is the entity table's:
        // arrow_pierce): whom it has gone through - the first of them in pierced_, and how many there are.
        u32 sound = kNone;
        u32 pierced = kNone;
        u8 pierced_count = 0;
        // ShulkerBullet: whom it is after (finalTarget), the way it goes now (currentMoveDirection, a Direction;
        // kNoBulletDir: none) and for how many ticks more (flightSteps), and what its velocity is drawn towards
        // (targetDeltaX, Y, Z).
        entity::Ref target;
        u8 dir = kNoBulletDir;
        i32 steps = 0;
        double steer[3] = {0, 0, 0};
        // FireworkRocketEntity: for how many ticks it has flown and will (life, lifetime), and whom it is attached to
        // (attachedToEntity - the entity table has the id its viewers are told, which stays when that one is gone).
        i32 life = 0, lifetime = 0;
        entity::Handle attached = 0;
        // EyeOfEnder: whether it was sent anywhere (target != null; where to is `steer`), whether it is an item again when its
        // `life` is over (surviveAfterDeath).
        bool has_target = false, survives = false;
        u8 no_deflect = 5;       // WindCharge.noDeflectTicks: for so many ticks more nothing turns it back (no other shot asks)
        i8 explosion_power = 1;  // LargeFireball.explosionPower, a byte that a tag may say anything of
        // An arrow in the ground is where a player's reach may find it (arrow_grid_), and what can itself be hit where what
        // flies does (target_grid_): its place in its cell.
        bool in_grid = false;
        u32 cell = 0;
        i32 gx = 0, gz = 0;
        // ...and so is one that a piston has pushed loose, up to this time of the game: the rest of the push is to find it.
        u64 loose_until = 0;
        // ThrownEnderpearl.ticketTimer: so many ticks more, and the chunks about it are held anew (Game::hold_pearl).
        u8 ticket_timer = 0;
        // ...and its place in shot_cells_, while those are kept.
        u32 place = 0;
        i32 px = 0, pz = 0;
    };
    static u8 shot_kind(u32 type);
    static ItemStack default_shot_item(u8 kind);
    static bool arrow_kind(u8 kind) {
        return kind == kShotArrow || kind == kShotSpectral || kind == kShotTrident;
    }  // AbstractArrow: what stays where it hits, and is picked up again
    static bool potion_kind(u8 kind) {
        return kind == kShotSplashPotion || kind == kShotLingeringPotion;
    }  // AbstractThrownPotion
    static bool fireball_kind(u8 kind) {
        return kind == kShotSmallFireball || kind == kShotDragonFireball || kind == kShotLargeFireball ||
               kind == kShotWitherSkull;
    }
    static bool has_item(u8 kind) {
        return kind != kShotBullet && kind != kShotDragonFireball && !wind_charge_kind(kind) && kind != kShotHook &&
               kind != kShotSpit && kind != kShotWitherSkull;
    }  // shown, or picked up, as a stack
    static bool wind_charge_kind(u8 kind) {
        return kind == kShotWindCharge || kind == kShotBreezeWindCharge;
    }  // AbstractWindCharge
    // AbstractHurtingProjectile: what speeds up by a power of its own (Cold::power) and flies by tick_fireball.
    static bool hurting_kind(u8 kind) { return fireball_kind(kind) || wind_charge_kind(kind); }
    // What a blow, and what else flies into it, sends another way (Game::redirect_shot).
    static bool redirectable(u32 type) {
        return proto::gen::tag::has(proto::gen::tag::entity_type::kRedirectableProjectile, type);
    }
    // Of what flies, what something else that flies can hit, and a spear (ShulkerBullet.isPickable; Projectile.isPickable:
    // #redirectable_projectile as the jar has it): it is in target_grid_. (What a data pack takes out of the tag is there and is
    // not hit; what it puts in is redirected by a blow and by an explosion, and by nothing that flies.)
    static bool target_kind(u8 kind) { return kind == kShotBullet || wind_charge_kind(kind) || kind == kShotLargeFireball; }
    static const phys::Kind& body_of_shot(u8 kind);
    bool is_shot(u32 slot) const { return slot < shots_.size() && shots_[slot].kind != kNoShot; }
    u32 add_shot(u32 type, Uuid uuid, double x, double y, double z, const double velocity[3], float yaw, float pitch,
                 ItemStack stack, u32 owner);
    void remove_shot(u32 slot, bool told = false);
    u32 shot_owner(u32 slot, bool though_dead = false);
    void tick_shot(u32 slot, u32 row);
    void tick_thrown(u32 slot, u32 row);
    void hold_pearl(u32 slot);
    void tick_arrow(u32 slot, u32 row);
    void shot_took_fire(u32 slot, const double began[3]);
    bool can_be_hit(u32 row) const;
    void pickable_in(const world::Aabb& area, std::vector<u32>& rows);
    void move_in_target_grid(u32 slot, double x, double z);
    // What flies, can be hit and touches `area`: `f(row)`.
    template <class F>
    void targets_in(const world::Aabb& area, F&& f) const {
        if (LIKELY(target_grid_.size() == 0)) return;
        target_grid_.for_each(push_cell_of(area.min[0] - kTargetReach), push_cell_of(area.min[2] - kTargetReach),
                              push_cell_of(area.max[0] + kTargetReach), push_cell_of(area.max[2] + kTargetReach), [&](u32 slot) {
                                  const u32 row = ents_.by_slot(slot);
                                  if (world::intersects(area, box_of(row))) f(row);
                              });
    }
    // All that flies, for who asks what of it is near: `f(slot)` for every shot that may touch `area`, and for others - whoever
    // asks looks at each. (What is asked in the midst of a shot's tick finds that one where it is by now: it has moved, and says
    // so when its tick is over.) `f` neither makes nor removes a shot.
    template <class F>
    void shots_near(const world::Aabb& area, F&& f) {
        if (LIKELY(shot_slots_.size() < kManyShots)) {
            for (const u32 slot : shot_slots_) f(slot);
            return;
        }
        shots_asked_ = tick_;
        keep_shot_cells(true);
        if (ticking_shot_ != kNone) move_in_shot_cells(ticking_shot_);
        const auto cell = [](double v) { return ShotCells::cell_of(proto::floor_int(v)); };
        shot_cells_.for_each(cell(area.min[0] - kTargetReach), cell(area.min[2] - kTargetReach), cell(area.max[0] + kTargetReach),
                             cell(area.max[2] + kTargetReach), f);
    }
    void keep_shot_cells(bool keep);
    void enter_shot_cells(u32 slot);
    void leave_shot_cells(u32 slot);
    void move_in_shot_cells(u32 slot);
    bool shot_can_hit(u32 slot, u32 target, u32 owner) const;
    bool shot_outside_owner(u32 slot, u32 row, u32 owner, const double velocity[3]);
    // Projectile.canHitEntity, of a part of the dragon in the row `dragon`: not yet, for one that the dragon, or who sits on it,
    // shot and that is not clear of them.
    bool shot_spares_parts(const Shot& s, u32 owner, u32 dragon) const {
        return owner != kNone && !s.left_owner && same_vehicle(owner, dragon);
    }
    u32 shot_meets(u32 slot, u32 row, const double from[3], const double to[3], const double velocity[3], u32 owner,
                   double at[3]);
    static float shot_margin(const Shot& s);
    bool shot_deflected(u32 slot, u32 target);
    bool shot_may_break(u32 slot, proto::BlockPos pos);
    bool shot_may_interact(u32 slot, proto::BlockPos pos);
    void deflect_shot(u32 slot, double power);
    void deflect_shot(u32 slot, const double (&power)[3]);                                  // ...an axis its own
    void shot_knocks(u32 slot, u32 victim, u32 owner, const entity::DamageSource& source);  // AbstractArrow.doKnockback
    float deflect_turn_ = 0.0f;  // ...and by how much the last one was turned
    void shot_hit_block(u32 slot, const world::ClipHit& hit);
    bool shot_hit_entity(u32 slot, entity::Handle target, const double at[3]);  // true: it was deflected
    void shot_fired(u32 slot);
    EventSource shot_source(u32 slot);
    void shot_landed(u32 slot, const EventSource& itself, double x, double y, double z);
    void shot_landed_in(u32 slot, proto::BlockPos pos, const EventSource* itself = nullptr);
    void thrown_hit(u32 slot, const double (&at)[3]);
    // ---- what breaks and spills (server/entities/potions.cpp): a splash potion, a lingering one, a bottle o' enchanting.
    // `at`: where it hit; `block`: ...a block, null: `victim`.
    void potion_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block);
    void potion_reaches(u32 slot, const item::PotionFacts& potion);
    void splash_effects(u32 slot, const ItemStack& stack, const double at[3]);
    entity::Ref owner_away(u32 slot) const;
    void lingering_cloud(u32 slot, const ItemStack& stack, entity::Handle victim);
    void douse_fire(u32 slot, proto::BlockPos pos);
    bool on_fire(u32 row) const;
    void extinguish(u32 row);
    void experience_bottle_hit(u32 slot, const double at[3], const world::ClipHit* block);
    void egg_hit(u32 slot);
    void pearl_hit(u32 slot);
    void pearl_takes(u32 pi, const double to[3], bool mite, bool cooldown);
    void pearl_takes_other(u32 owner, const double to[3]);
    void pearl_lands_with(u32 pi, const double at[3]);
    void pull_owner(u32 slot, const double to[3]);
    u32 shoot_from(u32 type, u32 shooter, ItemStack stack, float y_offset, float power, float uncertainty, float angle = 0.0f);
    Used throw_item(u32 pi, const ItemStack& held, u32 hand);
    u32 shoot_towards(u32 type, const double at[3], const double towards[3], ItemStack stack, float power, float uncertainty,
                      u32 owner = kNone);
    u32 shoot_stack(const double at[3], const double towards[3], ItemStack stack, float power, float uncertainty,
                    u8 pickup);  // (server/redstone/dispense_items.cpp)
    void shot_hits_block(u32 slot, const world::ClipHit& hit, world::BlockState state);
    // ---- a firework rocket (server/entities/fireworks.cpp), and what who glides pays for it. `towards`: shot that way (`power`,
    // `uncertainty`), where it does not go up by itself.
    u32 make_rocket(const double at[3], ItemStack stack, u32 owner, bool at_angle, const double* towards = nullptr,
                    float power = 0.0f, float uncertainty = 0.0f);
    Used use_rocket_on(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    bool use_rocket(u32 pi, const ItemStack& held, u32 hand);
    u32 attached_to(const Shot& s) const;
    void let_go_of_rockets(u32 row);
    void rocket_pulls(u32 who, phys::Motion& m);
    void tick_rocket(u32 slot, u32 row);
    void rocket_hit_block(u32 slot, const world::ClipHit& hit, world::BlockState state);
    void explode_rocket(u32 slot, const world::ClipHit* hit = nullptr, world::BlockState state = world::kAir);
    std::vector<entity::Handle> rocket_near_;  // (explode_rocket's: who is near enough to be hurt)
    void wear_wings(u32 pi);
    void fly_into_wall(u32 pi, float damage);
    // ---- a trident (server/entities/tridents.cpp): held up, thrown - or whoever holds it flies -, stuck, come back.
    Used use_trident(u32 pi, const ItemStack& held, u32 hand);
    bool release_trident(u32 pi, u32 hand, i32 held_for);
    void tick_trident(u32 slot, u32 row);
    bool trident_hit_entity(u32 slot, entity::Handle target, const double at[3]);  // as shot_hit_entity
    static void within_block(const world::ClipHit& hit, double (&at)[3]);
    void shot_struck_block(u32 slot, const world::ClipHit& hit);
    void trident_hit_block(u32 slot, const world::ClipHit& hit);  // EnchantmentHelper.onHitBlock: channeling
    void channeling_strikes(const ItemStack& stack, u32 direct, u32 cause, const double at[3], u32 source, bool silent);
    // ...and whoever one takes along (riptide). weapon_item: LivingEntity.getWeaponItem, of a player.
    bool spinning(u32 pi) const { return (ents_.living_flags[pi] & entity::living_flag::kSpinAttack) != 0; }
    void tick_spin(u32 pi);
    std::vector<u32> spin_rows_;  // (tick_spin's: whom its way touches)
    const ItemStack& weapon_item(u32 pi) const;
    const ItemStack& weapon_of(u32 row) const;  // ...of anybody, and of what flies (Entity.getWeaponItem)
    void wear_weapon_item(u32 pi, i32 amount);
    // ---- wind charges (server/entities/wind_charges.cpp): a player's, a dispenser's, a breeze's.
    Used use_wind_charge(u32 pi, const ItemStack& held, u32 hand);
    void tick_wind_charge(u32 slot, u32 row);
    void wind_charge_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block);
    u32 make_wind_charge(const phys::Motion& m, const float rot[2], const ItemStack& stack, u32 owner,
                         u32 type = proto::gen::entity_type::kWindCharge);
    u32 shoot_wind_charge(const double at[3], const double way[3], const ItemStack& stack, float power, float uncertainty,
                          u32 type = proto::gen::entity_type::kWindCharge, u32 owner = kNone);
    void wind_bursts(u32 slot, double x, double y, double z);
    // ...and what is thrown back (#redirectable_projectile), by a blow or by what else flies: a ghast's fireball besides, and
    // what that does where it hits.
    void large_fireball_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block);
    void large_fireball_explodes(u32 slot);
    void fireball_killed_from_height(u32 slot);  // (every AbstractHurtingProjectile's)
    // ...and what a wither shoots (server/mobs/wither_skulls.cpp)
    void shoot_wither_skull(MobTick& t, const double from[3], const double direction[3], bool dangerous);
    void wither_skull_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block);
    void wither_skull_explodes(u32 slot);
    bool redirect_shot(u32 slot, const double* way, const entity::Ref& owner);
    bool deflect_projectile(u32 pi, u32 row);
    void shot_redirects(u32 slot, u32 target, const double* momentum = nullptr);
    void own_shot(u32 slot, const entity::Ref& owner);
    // ---- the eye of ender that is thrown (server/entities/ender_eyes.cpp).
    // Where the strongholds are: a worker finds them as this game begins (`rings` is its while it is `out`), and nothing
    // changes them afterwards.
    struct Strongholds {
        worldgen::RingStarts rings;
        u64 began_ns = 0;
        bool sought = false;   // this world has any
        bool out = false;      // a worker has it
        bool stopped = false;  // the server is closing
        struct Waits {
            entity::Handle who;
            u8 hand;
            u8 times;  // how often it was clicked (kMostWaiting: no more than that is counted)
        };
        static constexpr u8 kMostWaiting = 64;
        std::vector<Waits> waiting;  // who has thrown one before they were known
        // ...and who has where #eye_of_ender_located is not what the jar has in it: each click is a search of its own, and
        // these are in the order those come back in.
        std::vector<Waits> looking;
    } strongholds_;
    bool strongholds_known() const { return !strongholds_.out && strongholds_.rings.done; }
    void find_strongholds();
    void send_strongholds();
    static void strongholds_work(base::Task& t);
    static void strongholds_done(base::Task& t);
    void stop_strongholds();
    Used throw_ender_eye(u32 pi, const ItemStack& held, u32 hand);
    void throw_waiting_eyes();
    void throw_waiting_eye(entity::Handle who, u32 hand, const i32* to);
    static void eye_looked(Game& g, entity::Handle who, const worldgen::Search& search);
    Used launch_ender_eye(u32 pi, const ItemStack& held, u32 hand, const i32* to);
    void tick_ender_eye(u32 slot, u32 row);
    // ---- fishing (server/entities/fishing.cpp): the rod, and the hook on its line. A FishingHook is what one has beside its
    // Shot, by its slot: made by add_shot, let go of by remove_shot.
    entity::BySlot<FishingHook> hooks_;
    Used use_fishing_rod(u32 pi, const ItemStack& held, u32 hand);
    u32 hook_of(u32 pi) const;
    void let_go_of_hook(u32 pi);
    void on_hook_gone(Note note);
    void fishing_hook_made(u32 slot, u32 owner);
    void fishing_hook_gone(u32 slot);
    bool stops_fishing(u32 row, u32 owner) const;
    void tick_fishing_hook(u32 slot, u32 row);
    u32 hook_meets(u32 slot, u32 row, const phys::Flight& f, const double velocity[3], u32 owner, double at[3]);
    void hook_hits_entity(u32 slot, u32 target);
    void hook_hits_block(u32 slot, const world::ClipHit& hit);
    i32 draw_in_hook(u32 pi, u32 slot, const ItemStack& rod);  // how much the rod wears by it
    void roll_fishing(u32 hook_row, const ItemStack& rod, const double (&at)[3], bool open_water, float luck,
                      std::vector<ItemStack>& out);
    // ---- lightning (server/lightning.cpp). strike_lightning: a bolt that comes down there - of whom it is, for what it kills
    // and for channeling (LightningBolt.setCause), kNone: nobody's; `visual`: it hurts and lights nothing (setVisualOnly). Its
    // row, kNone where there is no room. struck_by_lightning: Entity.thunderHit, by class - of the entity in `row`, by the bolt
    // in the slot `bolt`.
    u32 strike_lightning(double x, double y, double z, u32 cause = kNone, bool visual = false);
    void struck_by_lightning(u32 row, u32 bolt);
    void thunder_hit(u32 row);  // Entity.thunderHit, of anybody ("super.")
    void tick_lightning(u32 slot, u32 row);
    struct Bolt {
        u32 slot = 0;
        i32 life = 2;              // LightningBolt.START_LIFE
        i32 flashes = 0;           // ...how often it is seen again
        bool visual = false;       // visualOnly
        entity::Handle cause = 0;  // whose it is; 0: nobody's. (Vanilla asks it for one criterion alone, CHANNELED_LIGHTNING.)
        i32 fires = 0;             // blocksSetOnFire: a criterion's to ask as well (LightningBoltPredicate)
        std::vector<entity::Handle> hit;  // hitEntities: who is no bystander of it (LIGHTNING_STRIKE)
    };
    std::vector<Bolt> bolts_;  // (each there for a second or so)
    // Whom a bolt has changed, and which the last was that did: MushroomCow.lastLightningBoltUUID - kept while there is any bolt,
    // for a UUID that is gone does not come again.
    struct Changed {
        entity::Handle who;
        Uuid by;
    };
    std::vector<Changed> changed_by_bolt_;
    std::vector<u32> bolt_near_;
    std::vector<entity::Handle> bolt_hits_;
    std::vector<entity::Handle> bolt_targets_;  // (lightning_target's)
    Bolt* bolt_of(u32 slot);
    u32 add_bolt(Uuid uuid, double x, double y, double z, float yaw, float pitch);
    void bolt_gone(u32 slot);
    i32 bolt_lights(proto::BlockPos pos, u32 more);  // how many
    void bolt_seen(const Bolt& bolt, double x, double y, double z);
    void bolt_powers_rod(proto::BlockPos pos);
    void bolt_cleans_copper(proto::BlockPos struck);
    void bolt_hits(Bolt& bolt, double x, double y, double z);
    bool changed_before(u32 row, u32 bolt);
    bool pig_struck(u32 row);
    // ...and where it comes from: ServerLevel.tickThunder.
    void tick_thunder();
    void thunder_in(i32 cx, i32 cz);
    proto::BlockPos lightning_target(i32 x, i32 z);
    bool nearest_rod(proto::BlockPos center, proto::BlockPos& rod);
    void note_rod(i32 cx, i32 cz);
    u64 thunder_in_ = 0;  // draws_before_hit: how many chunks are passed by before the next that is struck
    void amethyst_chimes(proto::BlockPos pos);
    void button_check_pressed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- what shoots (server/items/ranged_weapons.cpp): a bow and a crossbow
    static constexpr i32 kNoArrows = -1, kCreativeArrow = -2;  // find_arrows: where there are none in the inventory
    static constexpr i32 kWeaponUse = 72000;                   // BowItem.getUseDuration, CrossbowItem.getUseDuration
    i32 find_arrows(u32 pi, const ItemStack& weapon) const;
    void release_using(u32 pi);
    bool release_bow(u32 pi, u32 hand, i32 held_for);
    ItemStack ammo_at(u32 pi, i32 at) const;
    i32 drawn_at_once(const ItemStack& weapon, const ItemStack& ammo, u32 shooter);
    u32 draw_ammo(u32 pi, const ItemStack& weapon, i32 at, std::vector<ItemStack>& drawn);
    u32 draw_ammo(const ItemStack& weapon, const ItemStack& ammo, bool free_of_it, u32 shooter, std::vector<ItemStack>& drawn);
    void shoot_projectiles(u32 row, u32 hand, std::span<const ItemStack> projectiles, float power, float uncertainty,
                           bool critical, u32 target);
    void use_crossbow(u32 pi, const ItemStack& held, u32 hand);
    void crossbow_tick(u32 row, u32 hand, i32 used);
    bool load_crossbow(u32 pi, u32 hand);
    void shoot_crossbow(u32 row, u32 hand, float power, float uncertainty, u32 target);
    // CrossbowItem.startSoundPlayed, midLoadSoundPlayed: fields of the item and not of whoever loads one, so that two who do it
    // at once take each other's sounds away - as on a vanilla server. (There one pair is all the dimensions'.)
    bool crossbow_start_heard_ = false, crossbow_mid_heard_ = false;
    u32 make_arrow(u32 type, u32 slot, const ItemStack& weapon, u8 pickup, bool critical);
    void spawned_of(u32 slot, const ItemStack& stack, u32 at = ~0u);  // (`at`: where that is, as Enchants has it; ~0: nowhere)
    bool name_after_stack(u32 row, const ItemStack& stack);
    void arrow_hurt(u32 slot, entity::Handle target, const entity::DamageSource& source);
    void sync_arrow_grid(u32 slot);
    void pick_up_arrows(u32 pi);
    void tipped_arrow_fades(u32 slot);
    void arrow_hit_entity(u32 slot, entity::Handle target);
    // Whom an arrow's way in one tick goes through, the one that stands nearest first: AbstractArrow.stepMoveAndHit's
    // `entitiesHit`.
    struct ArrowMeets {
        entity::Handle who;
        u32 part;             // of a dragon: which (Shot::met_part, as it is hit)
        double at[3], order;  // where, and how far from where the arrow was the entity stands, squared
    };
    void arrow_meets(u32 slot, u32 row, const double from[3], const double to[3], const double velocity[3], u32 owner);
    std::vector<ArrowMeets> arrow_meets_;
    // Whom the arrows in the air have gone through: a list an arrow, of nodes that are kept (no arrow allocates).
    struct Pierced {
        entity::Handle who;
        u32 part;  // of a dragon: which
        u32 next;
        u32 killed = kNone;  // piercedAndKilledEntities: what it was, if it died of that
    };
    std::vector<Pierced> pierced_;
    u32 pierced_free_ = kNone;
    bool has_pierced(const Shot& s, entity::Handle who, u32 part) const;
    void pierce(Shot& s, entity::Handle who, u32 part);
    void forget_pierced(Shot& s);
    void arrow_killed(u32 slot, u32 owner, entity::Handle target, u32 type);
    void arrow_hit_block(u32 slot, const world::ClipHit& hit, world::BlockState state);
    void enter_still_grid(u32 slot, double x, double z, float width);
    void leave_still_grid(u32 slot);
    void move_in_still_grid(u32 slot, double x, double z);

    // ---- what hangs on a block (server/entities/hanging.cpp): frames and paintings, and a cushion, which lies on one
    const Hung* hung_of(u32 row) const;  // null: it does not hang
    bool hangs(u32 row) const { return entity::is_attached(ents_.type[row]); }
    void hang(u32 slot, proto::BlockPos pos, u32 dir);
    u32 make_hung(u32 type, proto::BlockPos pos, u32 dir);
    void face(u32 slot, u32 dir);
    void rehang(u32 slot);
    void set_hung_pos(u32 slot, proto::BlockPos pos);
    void hung_goes(u32 slot, double x, double y, double z);
    void unhang(u32 slot);
    bool hung_alone(u32 type, const world::Aabb& box, u32 dir, u32 but, bool strict) const;
    bool hung_fits(u32 type, proto::BlockPos pos, u32 dir, const world::Aabb& box, u32 but) const;
    bool hung_survives(u32 row) const;
    void tick_hung();
    void take_down(u32 slot, u32 by, bool killed = true);
    void kill_hung(u32 row, u32 by);
    void drop_before(const double at[3], u32 dir, ItemStack stack);
    void hung_sound(u32 row, u32 sound);
    void set_framed(u32 row, ItemStack stack);
    bool hurt_hung(u32 row, const entity::DamageSource& source);
    bool hung_struck(u32 pi, u32 row);
    void push_hung(u32 row);
    Used use_frame(u32 pi, u32 row, u32 hand);
    ItemStack picked_hung(u32 row) const;
    i32 frame_signal(proto::BlockPos at, u32 dir) const;
    u32 draw_painting(proto::BlockPos pos, u32 dir);
    Used hang_item(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    void write_hung_tag(u32 row, nbt::Writer& w) const;
    bool is_cushion(u32 row) const {
        return ents_.type[row] == proto::gen::entity_type::kCushion;
    }  // (server/entities/cushions.cpp)
    bool cushion_stays(const world::Aabb& box) const;
    bool cushion_buried(const world::Aabb& box) const;
    Used place_cushion(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    Used sit_on_cushion(u32 pi, u32 row);
    u32 make_cushion(const double at[3]);
    void put_cushion(u32 slot, const double at[3]);
    bool burn_cushion(u32 slot);
    bool check_cushion(u32 slot);
    ItemStack cushion_item(u32 row) const;
    std::vector<Hung> hung_;         // all there are, in no order
    std::vector<u32> hung_of_slot_;  // by entity slot: its place in hung_, kNone where it does not hang
    // ...and their slots by the pass over the entities they are looked at in, modulo how many lists there are: each in its
    // hundred and first tick, and every hundred and first from there on (BlockAttachedEntity.ticksSinceLastCheck).
    std::array<std::vector<u32>, hanging::kCheckInterval + 1> hung_due_;

    // ---- what is not grown up (server/mobs/ageable.cpp): AgeableMob's age, of the kinds that can be a baby
    static bool can_be_baby(u32 type);
    static bool grows_up(u32 type);  // ...and grows up by itself
    PoseSize size_of_ageable(u32 row) const;
    PoseSize size_by_age(u32 row) const;
    static PoseSize young_size(u32 type);
    static PoseSize size_to_be(u32 type, const entity::Cold& cold);
    PoseSize size_of(u32 row) const;  // Entity.getDimensions of anything: a player's pose, a young one's size, its type's
    // (...as it is now: a camel that lies, a shulker as far as it is open. How large an entity is, is asked of this and of
    // box_of, never of its type.)
    // The pass over the entities that what is set now is first counted in: this one's, if none is under way.
    u64 next_pass() const { return entity_tick_ + (entities_ticked_ ? 1 : 0); }
    // Entity.firstTick is over: what is made larger from then on is moved to where that fits.
    bool had_ticks(u32 slot) const { return slot < movers_.size() && !movers_[slot].body.first_tick; }
    i32 age_of(u32 row) const;
    void set_age(u32 row, i32 age, bool loaded = false);
    void grown(u32 row, PoseSize small);
    void age_up(u32 row, i32 seconds, bool forced);
    bool can_age_up(u32 row) const;
    void grow_up_due();
    bool growing_up_ = false;  // ...is making somebody grown up, whose tick that ends is still to come
    bool fudge_position(double pos[3], float old_width, float old_height, float new_width, float new_height);
    bool find_free_position(const double centre[3], const double reach[3], const double size[3], world::Who who, double to[3]);
    bool hatch_chick(double x, double y, double z, float yaw, const ItemStack& egg);
    struct GrowingUp {
        u64 at;  // entity::Cold::grows_entered: when it is grown, as it was as this was entered (it may have waited since)
        entity::Handle who;
    };
    std::vector<GrowingUp> growing_;  // the babies that are growing up: a heap, the soonest first

    // ---- item entities (server/entities/item_entities.cpp)
    u32 spawn_item(ItemStack stack, double x, double y, double z, u64 pickup_delay = 40, u64 age = 0);
    u32 spawn_item(ItemStack stack, double x, double y, double z, double vx, double vy, double vz, u64 pickup_delay, u64 age = 0);
    // Entity.spawnAtLocation: what falls of an entity - nothing of a stack that is empty, or as worn as it can be.
    u32 spawn_at_location(ItemStack stack, double x, double y, double z);
    u32 add_item(Uuid uuid, float yaw, ItemStack stack, double x, double y, double z, double vx, double vy, double vz,
                 u64 pickup_delay, u64 age, i8 health);
    // (`told`, of this and of what removes an orb, a shot, a cloud, a spawner of items: the scoreboard knows that it is no more
    // (Scores::gone) - or it is not gone for good, and is to know nothing.)
    void remove_item(u32 slot, bool told = false);
    void set_lying(u32 slot, ItemStack stack);  // ItemEntity.setItem: another stack lies there, whatever burns it or not
    void tick_item(u32 slot, u32 row);
    void rest_item(u32 slot);
    void freeze_item(u32 slot);
    void merge_item(u32 k);
    void pick_up_items(u32 pi);
    void move_item_cell(u32 slot, double old_x, double old_z);
    // ItemEntity's `PickupDelay`, `Age` and `Health`, three shorts that a tag or a chunk's bytes may say anything in; and
    // the first two of the item at `k` as they are between two ticks.
    void set_item_state(u32 slot, i32 pickup_delay, i32 age, i32 health);
    i32 item_pickup_delay(u32 k) const;
    void set_item_thrower(u32 slot, const Uuid& who) { item_thrower_[item_of_slot_[slot]] = who; }
    u32 item_thrower(u32 slot) {  // ItemEntity.getOwner: whoever that is, if it is here
        // (An item entity without a stack - a spawner's, or a bare /summon's - is none of the item tables': kMoverEmptyItem.)
        if (slot >= item_of_slot_.size() || item_of_slot_[slot] == kNone) return kNone;
        const Uuid& who = item_thrower_[item_of_slot_[slot]];
        return who == Uuid{} ? kNone : entity_with(who);
    }
    i32 item_age(u32 k) const;
    u32 item_expires(u32 k) const;

    // ---- what moves by itself (server/entities/physics.cpp)
    // An entity's place among those that tick, and what Entity keeps about how it moves
    // (phys::Body). By entity slot; players have one too, for the grid of what can be pushed.
    struct Mover {
        u32 order = kNone;  // its place in tick_order_ - a player's, who is not in it: how many were as it came (tick_count)
        u8 kind = 0;        // gen::physics::kMover*: whose tick moves it, 0 = nobody's
        bool in_grid = false;
        bool in_still_grid = false;  // ...of what nothing moves: in still_grid_ instead
        bool asleep = false;         // at rest: see tick_entities()
        u8 patience = 0;             // an item that was asked whether it rests and did not: how long until it is asked again
        u32 cell = 0;                // its place in its cell of push_grid_, which is cell (gx, gz)
        i32 gx = 0, gz = 0;
        // What lives: are the attributes its tick reads its own (else: its type's, and a Kind
        // that was made once), and has one changed that its tick is to look at
        // (LivingEntity.refreshDirtyAttributes) - which: what follows of the most health it may have, or the
        // most absorption, follows where that changed and nowhere else? Both are attribute_changed()'s to set.
        static constexpr u8 kMostHealth = 1, kMostAbsorption = 2, kOther = 4, kRanges = 8;  // (kRanges: Locator::changed)
        bool own_physics = false;
        u8 attr_update = 0;
        // ...and nothing moves: is it in effects_pending_, to have its effects ticked (queue_effects)?
        bool effects_queued = false;
        u32 wall = kNone;  // ...and its place in its cell of wall_grid_, the same (gx, gz); kNone: it is no wall to anybody
        u32 ear = kNone;   // ...and, of one that listens (ClassHooks::ear), its place among those of its column in listeners_
        u64 retry = 0;     // ...not before this tick
        // Entity.pistonDeltas, of the tick pistonDeltasGameTime: how far pistons have moved it this tick, an axis each.
        u64 piston_tick = ~0ull;
        double piston_delta[3] = {0, 0, 0};
        phys::Body body;
        // Entity.lastCrystalSoundPlayTick and crystalSoundIntensity: what walks on amethyst rings the louder for it.
        i32 chimed = 0;
        float chime = 0;
        // Entity.extinguishSoundCooldown, as the tick of its own (tick_count) from which its fire is heard to go out again.
        i32 hisses_from = std::numeric_limits<i32>::min();
        // What a hit left behind (LivingEntity's cooldown, flinch and death counters): of what
        // lives, a player too. At rest for nearly all - and what is not, is not asleep.
        entity::Vitals vitals;
        // The pass over the entities its first tick is in, and as many later as went by where its chunk did not tick: what
        // Entity.tickCount is counted from (tick_count). (Of a player nothing reads it: Player::ticks.)
        u64 born = 0;
        // What the boots it wears do where it goes (server/entities/boots.cpp): whether they do anything, and have yet to be
        // run since they were put on; which rows of gen::combat::kQuickens are at work (a bit each: LivingEntity.
        // activeLocationDependentEnchantments); and the block it was in as they last were (LivingEntity.lastPos). (Where a data
        // pack has such an enchantment these are of all that it holds and wears, `quick` is the slots that are fresh, a bit
        // each, and kWalksAlways says that something of it acts with every tick: Enchants.) kBootsAsLeft: a mob's that wore as
        // they were put on, and are seen to be another pair for that: boots_left_.
        static constexpr u8 kBootsWorn = 1, kBootsFresh = 2, kWalksAlways = 4, kBootsAsLeft = 8;
        u8 boots = 0, quick = 0;
        i32 boots_at[3] = {0, 0, 0};
        // Of a mob at rest that nobody is near: its place in dozing_ (kNone: it is asked what it wants), and the pass over the
        // entities, by its lower half, before which it does not doze (docs/conventions/mob-ai.md, "Who dozes").
        u32 dozes = kNone;
        u32 awake_until = 0;
    };
    // What the tick of an item at rest reads, and all it reads: by entity slot like movers_, but
    // 32 bytes to the item where a Mover is over 200. With ten thousand items lying about the pass
    // over them is a walk down this array; through movers_ it was a cache miss an item - one
    // load, and 66 % of the pass (perf on a running server; the pass took 1.1 times what the
    // entity tracker took for the same items, now 0.3 times).
    struct ItemSleep {
        phys::ItemRest rest;
        u32 merge_at = 0;  // the tick of its next look around (every 40th of its life), as far as 32 bits say...
        u32 expires = 0;   // ...and of its last
        u8 phase = 0;      // (tickCount + id) & 3 is (entity_tick_ + phase) & 3
    };
    // tick_order_ holds entity slots; the top bits say what is at rest, so that a pass over the
    // list does not have to look anything up to skip it. (kNone, a hole, has them all.)
    // (A mob at rest still thinks: kAsleepThinks - Game::think_at_rest. A boat is asked who is about it: kAsleepBoat -
    // Game::boat_stirs. A lead's knot, which nothing moves, counts to a hundred: kAsleepKnot - Game::tick_knot; it is nobody's
    // Mover::asleep, and nothing wakes it.)
    static constexpr u32 kAsleep = 1u << 31, kAsleepItem = 1u << 30, kAsleepThinks = 1u << 29, kAsleepBoat = 1u << 28,
                         kAsleepKnot = 1u << 27, kSlotMask = kAsleepKnot - 1;
    static_assert(entity::kMaxEntities <= kSlotMask);
    // An item entity without a stack (/summon item): its first tick discards it.
    static constexpr u8 kMoverEmptyItem = 0xFF;
    // A crystal of the end (server/end/crystals.cpp): it has a tick, in which it goes nowhere.
    static constexpr u8 kMoverCrystal = 0xFE;
    // An evoker's fangs (server/mobs/evoker_fangs.cpp): likewise.
    static constexpr u8 kMoverFangs = 0xFD;
    void start_ticking(u32 slot, u8 mover);
    phys::World phys_world(u32 mover = kNone);
    // Who is a wall to whatever moves (server/entities/physics.cpp): a shulker that lives, a boat, a happy ghast at times
    // (be_wall) - and to a boat and a cart whoever can be pushed. `but`: who moves, by slot; nobody that sits on the same thing
    // is one to it.
    bool walls_in(const world::Aabb& area, u32 but, std::vector<world::Aabb>* boxes = nullptr) const;
    bool wall_boxes(const world::Aabb& area, u32 but, std::vector<world::Aabb>* boxes) const;
    bool collides_with_all(u32 slot) const;
    mutable std::vector<u32> wall_scratch_;
    bool no_collision(const world::Aabb& box, u32 but = kNone, world::Who who = {}) const;
    void enter_wall_grid(u32 slot);
    void leave_wall_grid(u32 slot);
    void wake_at_wall(u32 row);
    // How far a wall's box may reach from where it is: a happy ghast's is four blocks wide.
    static constexpr double kWallReach = 2.0;
    void be_wall(u32 row, bool on);
    struct Burnt {
        bool burned;  // a tick of burning took a point (Entity.baseTick)
        u32 lava;     // Entity.lavaHurt: once for each cell of lava it was in
        u32 fire;     // BaseFireBlock.entityInside: once for each block of fire it was in - a point each...
        u32 soul;     // ...or two, where the bit of that one is set here (soul fire)
        bool any() const { return burned || lava != 0 || fire != 0; }
        float fire_damage(u32 i) const { return (soul >> i & 1) ? 2.0f : 1.0f; }  // BaseFireBlock.fireDamage
    };
    Burnt took_fire(u32 row, phys::Body& b, const double before[3], bool living);
    // What is heard of an entity as it goes, and of its fire that goes out (server/entities/steps.cpp). A player's own client
    // makes a player's: they are the others'.
    void play_step(u32 row, phys::Body& b);
    void tell_move(u32 row, phys::Body& b);
    void tell_ticked(u32 slot);
    void tell_step(u32 row, const phys::Body& b, u8 heard, double x, double y, double z);
    void stepped_on(u32 row, proto::BlockPos at, bool carefully);
    void play_player_step(u32 pi, phys::Body& b);
    bool may_be_heard(u32 pi);
    void chime(u32 row, double x, double y, double z, bool unheard, u32 but);
    void splash(u32 row, double x, double y, double z, float volume);
    void hiss(u32 row, phys::Body& b);
    // play_sound, of what many make in a tick and few hear: asked are the players near its chunk (players_near), not
    // all there are. A volume over kNearVolume carries further than that list goes: of one it is play_sound.
    void play_sound_near(u32 sound, u32 source, double x, double y, double z, float volume, float pitch, u32 but = kNone);
    static constexpr float kNearVolume = 2.0f;  // (SoundEvent.getRange: heard thirty-two blocks off)
    void sound_to(const u32* rows, u32 n, const proto::cb::Sound& sound, u32 but);
    template <class Packet>
    void tell_sound(const u32* rows, u32 n, Packet sound, double range, u32 but);  // (block_entities.cpp's alone)
    i32 fire_of(u32 row) const;
    void stop_ticking(u32 slot);
    void tick_entities();
    void tick_living(u32 slot, u32 row, bool thought = false);
    bool push_entities(u32 row, float width, float height);
    void sleep(u32 slot);
    void wake(u32 slot);
    void rouse(u32 slot);
    // Who dozes: a mob at rest that is further than mobs.awake_within from every player - or any, where mobs.think is off - is
    // not asked what it wants. What a tick of the pass does with it is what it does with an armor stand that rests: nothing.
    static constexpr u32 kStaysAwake = 100;  // ticks, from whatever woke it
    static constexpr u32 kDozeTurns = 20;    // ...and in so many each of them is looked at once (tend_dozing)
    bool may_doze(u32 slot, u32 row, const ai::Mind& m);
    bool keeps_awake(u32 row, const ai::Mind& m);
    bool under_way(u32 row, const ai::Mind& m) const;
    void go_on(MobTick& t);
    void doze(u32 slot);
    void doze_over(u32 slot);
    void idle_for(u32 row, ai::Mind& m, u32 ticks);
    void tend_dozing();
    // How many passes over the entities have begun, by the lower half: what a mob that dozes has missed is counted by it.
    u32 passes_begun() const { return static_cast<u32>(next_pass() - 1); }
    // Something reached the mind of a mob and left its body alone - somebody to be after, a noise, what another tells it: it
    // is asked what it wants for a while, wherever it is. (Whatever wakes its body does that too: wake.)
    void stir(u32 slot) {
        if (LIKELY(awake_chunks_ == 0) || slot >= movers_.size()) return;
        movers_[slot].awake_until = static_cast<u32>(entity_tick_) + kStaysAwake;
        if (UNLIKELY(movers_[slot].dozes != kNone)) wake(slot);
    }
    void wake_near(proto::BlockPos pos);
    void wake_touching(const world::Aabb& box, u32 but);
    void wake_at_players();
    void push(u32 row, double x, double y, double z);
    void add_delta_movement(u32 row, double x, double y, double z);
    bool stays_put(u32 row) const;
    phys::Motion motion_of(u32 row) const;
    // What moved a player on the server - its client's packet, its own travel (phys::player_tick), a piston - leaves it a
    // velocity and no place: that is its client's to say. And what a teleport gives it: none, as a rule.
    void keep_velocity(u32 pi, const phys::Motion& m);
    void put_down(u32 pi, double vx = 0, double vy = 0, double vz = 0);
    void moving_effects(u32 slot, phys::Body& b, bool ticked = false) const;
    void store_motion(u32 row, const phys::Motion& m, phys::Body& b);
    void enter_push_grid(u32 slot, double x, double z, float width);
    void leave_push_grid(u32 slot);
    static float side_of(u32 type, float width);
    void left_grid(u32 type, float& widest, bool still);
    void look_as_far(float& widest, bool still) const;
    void grew_wider(u32 row);  // ...and of one whose class says how large it is, when it is said to be another size
    void move_in_push_grid(u32 slot, double x, double z);
    static float random_float_of(void* game) { return static_cast<Game*>(game)->random_float(); }

    // ---- a mob's mind (server/mobs/mobs.cpp; its goals: server/mobs/goals.hpp, goals_*.cpp). docs/conventions/mob-ai.md.
    // A mob type whose classes are ported (gen::mobs::kMobOf) thinks as vanilla's does: a mind is made with
    // its entity and gone with it. One whose tag says NoAI is not asked what it wants, and is not moved at all.
    friend struct Goals;
    friend struct Behaviors;
    // ---- what a class of mobs does of its own (server/mobs/class_hooks.hpp): the code of one family is a ClassCode of its own
    friend struct ClassHooks;
    template <class Family>
    friend struct ClassCode;
    // ---- a mob's Brain (server/mobs/brains.cpp, behaviors_*.cpp; docs/conventions/mob-ai.md, "The Brain"): made and
    // ended with its mind, ticked between its navigation and its controls (Game::think).
    void make_brain(ai::Mind& mind);
    void end_brain(ai::Mind& mind);
    void still_brain(MobTick& t);
    void brain_tick(MobTick& t);
    u64 brain_target(const ai::Mind& mind) const;
    bool brain_panicking(const ai::Mind& mind) const;
    u32 brain_ambient_sound(u32 row, const ai::Mind& mind, u32 sound) const;
    bool turn_body(u32 row, ai::Mind& mind, ai::Self& self);
    std::string debug_name(u32 row) const;
    void brain_dump(u32 row, const ai::Mind& mind, base::ByteBuf& out);
    void write_brain_tag(u32 row, nbt::Writer& w) const;
    bool has_brain_tag(u32 row) const;
    // A memory a tag kept (Brain.Packed): its type, its value - a number, places (of a GlobalPos or a BlockPos: one), or who
    // it is - and what it has left.
    struct SavedMemory {
        u8 memory;
        i64 value, ttl;
        std::vector<ai::Place> places;
        Uuid id{};
    };
    static bool read_brain_tag(nbt::Tag tag, std::vector<SavedMemory>& out);
    void load_brain(u32 row, std::span<const SavedMemory> kept);
    void remake_brain(ai::Mind& mind, u32 brain, std::span<const SavedMemory> kept, proto::BlockPos at);
    void change_brain(u32 row, u32 brain);  // (of who has no MobTick of it in hand: the caller's would keep the old brain's rows)
    void change_brain(MobTick& t, u32 brain);
    void renew_brain(MobTick& t, u32 brain);
    u32 scheduled_activity(u32 schedule, proto::BlockPos at) const;
    struct Sensed {  // one a sensor found, and how far off (squared)
        double distance;
        u32 row;
    };
    std::vector<Sensed> sensed_;  // (scratch: a sensor's turn)
    // The range of Sensor's TargetingConditions - one set for every mob in the game: the FOLLOW_RANGE of whichever
    // mob's sensor looked last (Sensor.updateTargetingConditionRanges), and of nobody's before the first did.
    double sensor_range_ = 16.0;
    void mob_play_sound(u32 row, u32 sound, float volume, float pitch);
    u32 sound_source(u32 row) const;  // Entity.getSoundSource, of whatever may be a mob that has one of its own
    // The armadillo (server/mobs/mob_armadillo.cpp).
    void armadillo_made(ai::Mind& mind);
    void armadillo_step(MobTick& t);
    void set_armadillo_state(u32 row, u32 state);
    bool armadillo_can_stay_rolled_up(u32 row) const;
    void armadillo_roll_up(u32 row);
    void armadillo_roll_out(u32 row);
    bool armadillo_scared_by(u32 row, u32 who);
    bool armadillo_tail(u32 row, ai::Mind& mind, ai::Self& self);
    float armadillo_damage(u32 row, float damage) const;
    void armadillo_hurt(u32 row, const entity::DamageSource& source);
    Used armadillo_interact(u32 pi, u32 row, u32 hand, const ItemStack& held);
    bool brush_off_scute(u32 row, const ItemStack& tool, u32 by = kNone);
    bool brush_armadillo(proto::BlockPos at, const ItemStack& tool);  // a dispenser's
    void write_armadillo_tag(u32 row, nbt::Writer& w, bool all) const;
    static u32 armadillo_state_named(std::string_view name);
    void armadillo_loaded(u32 row, bool has_scute_time, i32 scute_time, bool entered = true);
    // The zoglin and the hoglin, and HoglinBase (server/mobs/mob_hoglins.cpp).
    void zoglin_step(MobTick& t);
    void hoglin_throw(u32 row, u32 target);
    bool hoglin_hurt_and_throw(MobTick& t, u32 target, bool baby);
    void hoglin_step(MobTick& t);
    bool hoglin_converting(u32 row) const;
    bool hoglin_pacified(u32 row) const;
    u32 hoglin_sound(u32 row, const ai::Mind& mind) const;
    bool hoglin_attack(MobTick& t, u32 target);
    void hoglin_hurt(u32 row, const entity::DamageSource& source);
    void hoglin_age_changed(u32 row, bool baby);
    void hoglin_loaded(u32 row, i32 time_in_overworld, bool cannot_be_hunted);
    void write_hoglin_tag(u32 row, nbt::Writer& w, bool all) const;
    bool zoglin_attack(MobTick& t, u32 target);
    void zoglin_hurt(u32 row, const entity::DamageSource& source);
    void set_baby_zoglin(u32 row, bool baby);
    // The sniffer (server/mobs/mob_sniffer.cpp).
    void sniffer_made(ai::Mind& mind);
    void sniffer_step(MobTick& t);
    void sniffer_to(u32 row, u8 state);
    bool sniffer_before(u32 slot, u32& row);
    void sniffer_lays(u32 row);
    void sniffer_eats(u32 row);
    // The goat (server/mobs/mob_goat.cpp).
    void goat_made(ai::Mind& mind);
    void goat_step(MobTick& t);
    bool screams(u32 row) const { return (ents_.state(row) & entity::goat::kScreaming) != 0; }  // isScreamingGoat, of a goat
    void set_goat(u32 row, u8 what, bool is);
    void goat_cooldowns(u32 row, i32 long_jump, i32 ram);
    void finalize_goat(u32 row);
    void goat_aged(u32 row, bool baby);
    bool goat_drop_horn(u32 row);
    void goat_eats(u32 row);
    void write_goat_tag(u32 row, nbt::Writer& w, bool all) const;
    void set_head_yaw(u32 row, float yaw);
    // The creaking (server/mobs/mob_creaking.cpp): it does not move while it is looked at, and one that has a home - the block
    // of the creaking heart that made it - is hurt by nobody, and gone with that.
    bool creaking_frozen(u32 row) const {  // "!canMove()", of any entity
        return UNLIKELY(ents_.type[row] == proto::gen::entity_type::kCreaking) && ents_.creaking(row, entity::creaking::kFrozen);
    }
    bool heart_bound(u32 row) const {  // isHeartBound, of any entity
        return UNLIKELY(ents_.type[row] == proto::gen::entity_type::kCreaking) && ents_.creaking(row, entity::creaking::kHasHome);
    }
    void creaking_made(ai::Mind& mind);
    void creaking_before(u32 row);
    void creaking_looks(MobTick& t);
    bool creaking_can_move(MobTick& t);
    void creaking_activates(MobTick& t, u32 pi);
    void creaking_deactivates(MobTick& t);
    void creaking_step(MobTick& t);
    u32 creaking_blames(u32 row, const entity::DamageSource& source);
    bool creaking_hurt(u32 row, const entity::DamageSource& source, float damage);
    void creaking_dies(u32 row, const entity::DamageSource& source);
    void creaking_tear_down(u32 row);
    bool player_stuck_in(u32 row);
    void set_transient(u32 row, proto::BlockPos home);
    void write_creaking_tag(u32 row, nbt::Writer& w) const;
    // The frog (server/mobs/mob_frog.cpp).
    void frog_step(MobTick& t);
    void frog_memories(u32 row);
    bool frog_eats(u32 row) const;
    ai::Mind* mind_of(u32 slot) const { return slot < mind_of_slot_.size() ? mind_of_slot_[slot] : nullptr; }
    void make_mind(u32 slot);
    void end_mind(u32 slot);
    void remove_goals(MobTick& t);
    void register_goals(ai::Mind& m);
    bool no_ai(u32 row) const {
        const entity::Cold* c = ents_.cold(row);
        return c && (c->bits & entity::cold::kNoAi);
    }
    ai::Self self_of(u32 slot, u32 row, const phys::Kind& kind) const;
    i32 max_fall_of(u32 slot, u32 row) const;
    ai::NavEnv nav_env();
    // (`ticks`: for so many at once, of who is looked at once in so many.)
    bool despawn_check(u32 slot, u32 row, ai::Mind& mind, u32 ticks = 1);
    void ambient_sound(u32 row, ai::Mind& mind);
    i32 ambient_interval(u32 row, const ai::Mind& mind) const;
    void reset_ambient_sound(u32 row, ai::Mind& mind) { mind.ambient_sound_time = -ambient_interval(row, mind); }
    void play_ambient_sound(u32 row, const ai::Mind& mind);
    void think(MobTick& t);
    // ---- what swims (server/mobs/swimming.cpp; docs/conventions/physics.md, "What swims")
    void swims_on(u32 row, const ai::Mind& m, const phys::Kind& kind, phys::Body& b) const;
    bool wants_to_swim(u32 row, const ai::Mind& m) const;
    void stroke(MobTick& t, float speed);
    bool think_at_rest(u32 slot);
    // ---- what flies (server/mobs/flying.cpp): its move control, and what its body is told before its tick and in it
    void fly(MobTick& t, const proto::gen::mobs::FlyControl& how);
    void set_no_gravity(u32 row, bool on);
    void before_flight(u32 slot, u32 row);
    void acts_first(u32 row, phys::Motion& m);
    // ---- what an animal is beside its goals (server/mobs/mob_animals.cpp): love, breeding, what a hand does to one,
    // what it is one of and sounds like, a sheep's wool, a chicken's eggs
    void mob_made(ai::Mind& mind);
    void own_step(u32 row, ai::Mind& mind);
    void show_age_lock(u32 row, i32 left);  // AgeableMob.makeAgeLockedParticle
    bool in_love(u32 row);
    i32 love_time(u32 row) const;
    bool love_cause(u32 row, Uuid& cause) const;
    void set_love_time(u32 row, i32 ticks, const Uuid* cause = nullptr, bool aged = false);
    void forget_love_cause(u32 row);
    void set_in_love(u32 row, u32 pi);
    void reset_love(u32 row);
    bool panicking(u32 row) const;
    struct Offspring {
        u8 variant = 0, wool = 0;    // entity::Cold's, of the young one
        u8 state = 0;                // ...and a goat's: whether it screams
        i32 long_jump = 0, ram = 0;  // a goat's: what GoatAi.initMemories drew
        // A horse's: its coat (Horse.DATA_ID_TYPE_VARIANT), and what it has of both its parents - health, jump, speed
        // (setOffspringAttributes), where its class says so.
        i32 coat = 0;
        double traits[3] = {0, 0, 0};
        bool has_traits = false;
        u8 strength = 0;       // ...a llama's (Llama.getBreedOffspring)
        u32 type = ~0u;        // what it is, where that is not what the row of its parent says (gen::mobs::Mob::offspring)
        i64 of_class[6] = {};  // what its class's hooks hand on to it (ClassHooks::offspring, born)
        entity::Ref owner;     // Of what may be tame: whose it is from its birth, if anybody's (tame_offspring)
        bool tame = false;
    };
    Offspring offspring_of(u32 row, u32 partner);
    void goat_offspring(u32 row, u32 partner, Offspring& young);  // (mob_goat.cpp)
    u32 spawn_offspring(u32 type, double x, double y, double z, Offspring young);
    void breed(MobTick& t, u32 partner);
    void both_bred(MobTick& t, u32 partner);
    u32 who_bred(u32 row, u32 partner);  // getLoveCause of the one, or of the other: the player it is counted for, or kNone
    void mob_ate(u32 row);
    void animal_hurt(u32 row);
    void set_variant(u32 row, u32 id);
    void set_sound_variant(u32 row, u32 id);
    u32 choose_variant(const entity::VariantChoice& of, proto::BlockPos at);  // entity/variant_choice.hpp
    void set_wool(u32 row, u8 wool);
    u8 random_sheep_color(u32 climate);
    void finalize_animal(u32 row, SpawnGroup& group);
    const proto::gen::mobs::SoundSet* sound_set(u32 row) const;
    void loot_who(u32 row, loot::Who& who) const;
    std::vector<ItemStack> mob_loot(u32 row, u32 table, const ItemStack* tool = nullptr, u32 by = kNone);
    u32 convert_mob(u32 row, u32 type, bool keep = false, bool keep_pick_up = true);
    void convert_common(u32 old_slot, u32 slot, bool keep_pick_up);  // ...and what any mob that another became has of it
    void shear_sheep(u32 row, const ItemStack& tool, u32 source = proto::cb::Sound::kSourcePlayers);
    void shear_mooshroom(u32 row, const ItemStack& tool, u32 source = proto::cb::Sound::kSourcePlayers);
    Used mob_interact(u32 pi, u32 row, u32 hand);
    Used mob_interact_shared(u32 pi, u32 row, u32 hand);  // ...behind a class's own of it: "super."
    void set_egg_time(u32 row, i32 ticks);
    i32 egg_time(u32 row) const;
    void age_changed(u32 row, bool was_baby);
    void lay_eggs_due();
    // ---- where a chunk does not tick: ServerLevel.tick leaves an entity there before anything of it counts
    bool ticks_where_it_is(u32 row) const;  // DistanceManager.inEntityTickingRange, of the chunk it is in
    void passed_by(u32 slot, u32 row);
    void cold_waits(u32 row);
    struct Due {
        u64 at;  // the pass over the entities it is due in, as it was when this was entered
        entity::Handle who;
    };
    std::vector<Due> laying_;  // the chickens that count towards an egg: a heap, the soonest first
    // ---- leads (server/entities/leashes.cpp; docs/conventions/leashes.md)
    bool leashed(u32 row) const {  // Leashable.isLeashed
        if (LIKELY(ents_.leads.none())) return false;
        const entity::Lead* lead = ents_.leads.find(ents_.slot[row]);
        return lead && lead->held();
    }
    bool can_be_leashed(u32 row) const;
    double leash_distance(u32 row, u32 holder) const;
    bool can_lead(u32 row, u32 holder) const;
    void led_in(const double centre[3], entity::Handle holder, std::vector<entity::Handle>& out);
    void led_about(u32 row, entity::Handle holder, std::vector<entity::Handle>& out);
    void tell_lead(u32 row, i32 holder_id);
    void lead_sound(u32 row, u32 sound);
    void lead_to(u32 slot, u32 holder);
    bool let_go(u32 slot, bool item);
    void led_no_more(entity::Handle holder);
    bool hand_over(std::span<const entity::Handle> led, u32 holder);
    bool holds_leads(u32 row) const;
    void restore_lead(u32 slot);
    void lead_snaps(u32 slot);
    u32 lead_holder(u32 slot);
    void when_leashed_to(u32 slot, u32 row, u32 holder);
    // Mob.setHomeTo, clearHome: what a mob may not stray from (`radius`: any but -1, which is no home).
    void set_home(u32 slot, proto::BlockPos at, i32 radius);
    void clear_home(u32 slot);
    void tick_leash(u32 slot, const phys::World& w, const phys::Kind& kind, phys::Motion& m);
    void tick_still_leads();
    void still_turning(u32 slot) {  // Mob.stopInPlace: resetAngularLeashMomentum
        if (entity::Lead* lead = ents_.leads.find(slot)) lead->angular_momentum = 0;
    }
    bool drop_all_leads(u32 row, u32 by);
    bool shear_leads(u32 row, u32 by);
    Used leash_interact(u32 pi, u32 row, u32 hand);
    Used knot_interact(u32 pi, u32 row, u32 hand);
    Used bind_led(u32 pi, proto::BlockPos pos);
    u32 knot_at(proto::BlockPos pos) const;
    u32 make_knot(proto::BlockPos pos);
    void tick_knot(u32 slot);
    bool hurt_knot(u32 row, const entity::DamageSource& source);
    void take_knot(u32 row, bool killed, u32 by);
    // BlockAttachedEntity, whichever it is: what hangs, or a knot - which has nothing of a Hung's, and is no entity::is_attached.
    // And its push and move, of what would send it anywhere: it is down.
    bool attached(u32 row) const { return hangs(row) || ents_.type[row] == proto::gen::entity_type::kLeashKnot; }
    void knock_off(u32 row) { return hangs(row) ? push_hung(row) : take_knot(row, true, kNone); }
    void holders_of(u32 slot, std::vector<entity::Handle>& out);
    void write_leash_tag(u32 row, nbt::Writer& w) const;
    void holder_leaves(u32 pi, bool lives);
    void holder_is_back(u32 pi);
    void holder_is_lost(const Uuid& who);
    std::vector<u32> still_leads_;  // (tick_still_leads)
    // ...and what each of them was last looking for a way to. (Of one that is gone it stays until its slot leads another: what is
    // remembered is a search, whosever it was.)
    entity::BySlot<ai::NavAsked> led_asked_;
    // ---- a hand on an entity (server/mobs/interact.cpp)
    Used interact_on(u32 pi, u32 row, u32 hand, double y);
    // "InteractionResult.Success.withoutItem()": the stack in the hand had no part in the click that was answered last. Whoever
    // answers so sets it (leash_interact, a wolf that sits down or gets up); on_interact clears it before it asks, and reads it.
    bool without_item_ = false;
    Used name_with_tag(u32 pi, u32 row, u32 hand);
    Used egg_on_mob(u32 pi, u32 row, u32 hand);
    // ---- a fight (server/mobs/mobs.cpp: whom a mob is after and how it hits; server/mobs/mob_monsters.cpp: what a
    // monster is beside its goals - the sun, a zombie's young, a creeper's fuse, a spider's wall, a skeleton's bow)
    MobTick tick_of(u32 slot, u32 row, ai::Mind& mind, const phys::Kind& kind);
    // ---- a mob that steers what it sits on (Mob.getNavigation, getMoveControl: MobTick::way, goer), and one that carries a
    // mob (docs/conventions/riding.md, "Who steers"; server/mobs/mobs.cpp)
    u32 walks_for(u32 row) const;
    ai::Mind& way_of(const MobTick& t);
    const ai::Self& goer_of(const MobTick& t);
    ai::Self goer_;  // (goer_of's answer)
    void list_walker(ai::Mind& mind);
    bool carries_mob(u32 row) const;  // "getFirstPassenger() instanceof Mob"
    void update_control_flags(u32 row, ai::Mind& mind);
    // ---- who comes on whom (server/mobs/jockeys.cpp; docs/conventions/riding.md): what a finalizeSpawn makes beside its mob,
    // all by slot, for each of them makes entities; a chicken that is ridden; and who sits where when one mob becomes another
    u32 make_beside(u32 slot, u32 type, SpawnReason reason, bool turned = true);
    void seat_beside(u32 slot, u32 vehicle, bool force = false, bool event = false);
    u32 chicken_near(u32 row) const;
    void come_on_chicken(u32 slot, bool may);
    void carry_skeleton(u32 slot, SpawnReason reason);
    void come_on_camel_husk(u32 slot, SpawnReason reason);
    void carry_zombie(u32 slot);
    void come_on_nautilus(u32 slot, SpawnReason reason);
    void set_chicken_jockey(u32 row, bool on);
    bool chicken_jockey(u32 row) const;  // Chicken.isChickenJockey
    void hand_over_seats(u32 from, u32 to);
    u32 target_of(u32 row, const ai::Mind& mind) const;
    void set_target(u32 row, ai::Mind& mind, u32 target);
    void alert_others(MobTick& t, std::span<const unsigned short> types, u32 whom, bool grown_only = false,
                      bool (*only)(const Game& g, u32 other) = nullptr);
    bool can_attack(u32 row, u32 target) const;
    const entity::Ref* hurt_from_elsewhere(u32 row);
    u32 last_hurt_by_mob(u32 row);
    bool back_since(u32 pi, u32 row,
                    i32 ago) const;  // it is a player that has come back from its death within `ago` ticks of `row`
    void hurt_by_mob(u32 row, const entity::DamageSource& source);
    void write_hurt_by(u32 row, nbt::Writer& w) const;
    bool sees(MobTick& t, u32 target);
    bool within_melee_range(const MobTick& t, u32 target) const;
    bool mob_attack(MobTick& t, u32 target);
    bool hurt_target(MobTick& t, u32 target);
    void set_aggressive(u32 row, bool on);
    void mob_swing(u32 row);
    void remove_goal(MobTick& t, u32 goal);
    float light_magic(proto::BlockPos pos) const;
    float brightness_of(u32 row) const;
    bool sees_sky(proto::BlockPos pos) const;
    bool bright_outside() const;
    bool dark_outside() const { return !dim_type_.fixed_time && !bright_outside(); }  // isDarkOutside
    // ---- the attributes of a place (server/packs/environment.hpp; server/packs/places.cpp). **Who asks one** - each of those
    // below, a bed, a portal, a fire - **asks `places_` first**: where that is set (a data pack says something of a dimension's
    // type, a timeline, or what no row of a biome has; or a test's environment lets a timeline run) it is asked, and else a
    // constant, a row, or one of the functions of server/clock.hpp has the answer.
    bool burns_for_ever(world::BlockState state) const;  // DimensionType.infiniburn, where it is a pack's own set
    bool water_evaporates(proto::BlockPos pos) const;    // EnvironmentAttributes.WATER_EVAPORATES
    bool fast_lava() const { return LIKELY(places_ == nullptr) ? dim_type_.fast_lava : lava_is_fast_here(); }  // ...FAST_LAVA
    bool lava_is_fast_here() const;
    bool anchor_works(proto::BlockPos pos) const;
    bool clouds_at(proto::BlockPos pos, float& bottom) const;  // whether there are any, and where they begin (of places_ alone)
    i32 says(u32 attribute, proto::BlockPos pos) const;        // of a yes or no, and of what else is `whole` (AttributeWord)
    float says_number(u32 attribute, proto::BlockPos pos) const;  // ...of a number
    packs::Surroundings& surroundings();                          // whether or not anybody goes by it: made when first asked for
    void run_timelines(std::span<const u32> more);  // TestEnvironmentDefinition.Timelines: these as well, or no more
    void attributes_changed();                      // invalidateTickCache: a tick begins, or a clock was changed
    bool monsters_burn(proto::BlockPos pos) const;
    float moon_brightness(proto::BlockPos pos) const;
    float effective_difficulty(proto::BlockPos pos) const;
    float special_multiplier(proto::BlockPos pos) const;
    u32 count_of_types(std::span<const unsigned short> types) const;
    bool mob_before(u32 slot, u32& row, ai::Mind& mind);
    bool mob_after(u32 slot, u32 row, ai::Mind& mind, bool picks);
    void burn_undead(u32 row);
    void finalize_monster(u32 row, SpawnGroup& group, SpawnReason reason);
    // What a mob is made holding and wearing (server/mobs/equipment.cpp): Mob.populateDefaultEquipmentSlots and its
    // classes', populateDefaultEquipmentEnchantments, the pumpkin of Halloween - by slot (an item that is set may
    // have a skeleton reassess its weapon); false: the mob is gone.
    // `classes`: those of its type (Mob::classes).
    bool populate_equipment(u32 slot, const proto::gen::mobs::ClassMask& classes, float special);
    bool enchant_spawn_equipment(u32 slot, const proto::gen::mobs::ClassMask& classes, float special);
    bool halloween_head(u32 slot);
    void look_at_the_date();  // halloween_, from the clock
    void zombie_attributes(u32 row, float special, SpawnReason reason);
    bool conversion_tick(u32 slot, u32 row, ai::Mind& mind, const Conversion& how, bool afflicted);
    void write_conversion(u32 row, const ai::Mind& mind, const Conversion& how, bool afflicted, nbt::Writer& w) const;
    void conversion_loaded(u32 row, ai::Mind& mind, const Conversion& how, i32 affliction, i32 conversion);
    bool takes_frost(u32 row) const;
    bool baby_zombie(u32 row) const { return ents_.monster(row, entity::cold::kBabyZombie); }
    // Is it the body of a young one now - an AgeableMob below its age of nought, a Zombie whose DATA_BABY_ID says so?
    bool is_small(u32 row, const entity::Cold& cold) const {
        return (cold.age < 0 && proto::gen::entity_type::kInfo[ents_.type[row]].ageable) ||
               (cold.monster & entity::cold::kBabyZombie);
    }
    // Goat.getDefaultDimensions: in the middle of a long jump (Pose.LONG_JUMPING) it is seven tenths of its size.
    bool jumps_small(u32 row) const {
        return UNLIKELY(ents_.pose[row] == proto::gen::pose::kLongJumping) && ents_.type[row] == proto::gen::entity_type::kGoat;
    }
    // Is its body of another size than its type's for any reason: a young one's, that of one that sleeps (LivingEntity's
    // SLEEPING_DIMENSIONS), of a camel that lies (Pose.SITTING), of a sniffer that digs (Sniffer.getDefaultDimensions), of a goat
    // that jumps far, of a shulker (as far as it is open), of a cloud (as wide as it is now), of a salmon and a pufferfish? What
    // size that is, size_of says.
    bool has_own_size(u32 row, const entity::Cold& cold) const {
        const u32 type = ents_.type[row], pose = ents_.pose[row];
        if (is_small(row, cold) || pose == proto::gen::pose::kSitting || pose == proto::gen::pose::kSleeping) return true;
        if (LIKELY(!kSizedApart[type])) return sized_by_class(type);
        return (cold.state == entity::sniffer::kDigging && type == proto::gen::entity_type::kSniffer) || jumps_small(row) ||
               type == proto::gen::entity_type::kShulker || type == proto::gen::entity_type::kAreaEffectCloud ||
               sized_by_figure(type) || sized_by_class(type);
    }
    // ...of a type for a reason that no other has: asked for by one look, for every mob is, some times in a tick.
    static constexpr auto kSizedApart = [] {
        std::array<bool, proto::gen::entity_type::kCount> of{};
        for (const u32 type :
             {proto::gen::entity_type::kSniffer, proto::gen::entity_type::kGoat, proto::gen::entity_type::kShulker,
              proto::gen::entity_type::kAreaEffectCloud, proto::gen::entity_type::kSalmon, proto::gen::entity_type::kPufferfish})
            of[type] = true;
        return of;
    }();
    static bool sized_by_class(u32 type);                     // ClassHooks::size
    float scale_by_class(u32 row) const;                      // ClassHooks::scale; 1 of one that has none
    static std::span<const unsigned short> touching_types();  // ...and those that have ClassHooks::touched
    void touch_mobs(u32 pi);
    std::vector<entity::Handle> touch_scratch_;
    // AgeableMob.getBabyStartAge: what setBaby(true) sets - a sniffer is two days from grown, whatever else one.
    static constexpr i32 baby_start_age(u32 type) { return type == proto::gen::entity_type::kSniffer ? -48000 : -24000; }
    PoseSize long_jump_size(u32 row) const;  // Entity.getDimensions(Pose.LONG_JUMPING), whatever its pose is now
    void set_baby_zombie(u32 row, bool baby);
    void baby_zombie_loaded(u32 row, bool baby);
    bool creeper_tick(u32 slot, u32 row, ai::Mind& mind);
    void explode_creeper(u32 slot);
    void creeper_fell(u32 row, double distance);
    void set_swell_dir(u32 row, bool swelling);
    bool spider_climbs(u32 row, bool climbing);
    void reassess_weapon(u32 row);
    void shear_bogged(u32 row, const ItemStack& tool, u32 source = proto::cb::Sound::kSourcePlayers);
    void perform_ranged_attack(MobTick& t, u32 target, float power);
    void ranged_attack(MobTick& t, u32 target, float power);
    bool mob_holds(u32 row, u32 item) const;
    // ---- what a mob uses in a hand (server/mobs/item_use.cpp): any mob, any item
    bool mob_uses(u32 row) const { return (ents_.living_flags[row] & entity::living_flag::kUsingItem) != 0; }  // isUsingItem
    void mob_start_using(u32 row, ai::Mind& mind, u32 hand);           // `hand`: 0 the main one, 1 the other
    void mob_stop_using(u32 row, ai::Mind& mind, bool spent = false);  // spent: it was the last of its stack that it used
    void mob_release_using(u32& row, ai::Mind& mind);
    bool mob_use_tick(u32& row, ai::Mind& mind);
    void mob_finish_using(u32& row, ai::Mind& mind);
    void show_used(u32 row, u32 slot);
    // ...a crossbow (CrossbowAttackMob, Monster.getProjectile, CrossbowItem.tryLoadProjectiles)
    bool mob_load_crossbow(u32 row, u32 hand);
    void perform_crossbow_attack(MobTick& t, float power);
    void set_charging_crossbow(u32 row, bool charging);
    i32 crossbow_charge(u32 row, const ai::Mind& mind);  // CrossbowItem.getChargeDuration(getUseItem(), this)
    bool holds_in_main(u32 row, u32 item) const {        // "getMainHandItem().is(item)"
        const ItemStack& held = equipment(row, item::equip::kMainhand);
        return !held.empty() && held.item() == item;
    }
    bool can_use_non_melee(u32 row, const ItemStack& stack) const;             // Mob.canUseNonMeleeWeapon
    bool within_attack_range(const MobTick& t, u32 target, i32 margin) const;  // BehaviorUtils.isWithinAttackRange
    // ...and a spear that is held out
    struct Stab {  // LivingEntity.recentKineticEnemies: whom, and at which tick of the game
        entity::Handle whom;
        u64 at;
        u32 next;  // of the same mob's - or of the free ones; ~0: the last
    };
    std::vector<Stab> stabs_;
    u32 free_stab_ = ~0u;
    bool recently_stabbed(ai::Mind& mind, entity::Handle whom, u64 within);
    void forget_stabbed(ai::Mind& mind);
    bool mob_stab(u32 row, u32 slot, entity::Handle target, float base, bool deals_damage, bool deals_knockback, bool dismounts);
    // Entity.lastKnownPosition and lastKnownSpeed, of what a spear may touch or its holder may sit on - whatever lives, a boat,
    // what flies: how far each came in the tick before its last. By slot, and noted only while somebody asks (known_speed): who
    // holds a spear out, who sits on what pushes a sulfur cube.
    struct KnownSpeed {
        double at[3];     // where it was as its last tick began
        double speed[3];  // ...less where it was as the one before that did
        entity::Handle who;
        u64 pass;  // the pass over the entities that tick was in
    };
    std::vector<KnownSpeed> known_speeds_;
    u64 speeds_from_ = 0, speeds_until_ = 0;  // the passes in which they are noted; both 0: none
    void ask_known_speeds();
    void note_known_speed(u32 slot, u32 row);
    // At the head of its tick (Entity.baseTick): a spear is held out somewhere, or was of late.
    ALWAYS_INLINE void speed_asked(u32 slot, u32 row) {
        if (LIKELY(speeds_until_ == 0)) return;
        if (speeds_until_ >= entity_tick_)
            note_known_speed(slot, row);
        else
            speeds_until_ = 0;
    }
    void write_monster_tag(u32 row, nbt::Writer& w, bool all) const;
    void write_own_tag(u32 row, nbt::Writer& w, bool all) const;  // (server/save/entity_tags.cpp)
    void monster_made(ai::Mind& mind);
    // ---- a villager that a zombie kills (server/mobs/mob_zombie_villager.cpp)
    bool zombie_killed(u32 zombie, u32 row);
    // ...and what a villager and a zombie villager are (VillagerDataHolder)
    void draw_trade(u32 row);
    void finalize_villager_kind(u32 row);
    void settle_villager(u32 row, u32 kind);
    void write_villager_tag(u32 row, nbt::Writer& w) const;
    // ---- a door a mob breaks down (server/mobs/goals_doors.cpp)
    void set_can_break_doors(u32 row, bool on);
    bool mob_swinging(u32 row) const;
    // ---- a vindicator: an illager, a raider, one that patrols (server/mobs/mob_vindicator.cpp)
    // PatrollingMonster's `patrol_target`, `PatrolLeader`, `Patrolling`; Raider's `Wave`, `CanJoinRaid`, `RaidId`; Vindicator's
    // `Johnny`.
    struct RaiderTag {
        proto::BlockPos patrol_target{};
        bool has_patrol_target = false, leader = false, patrolling = false;
        i32 wave = 0, raid = 0;
        bool can_join_raid = false, has_raid = false, johnny = false;
    };
    static RaiderTag read_raider_tag(nbt::Tag tag);
    void raider_loaded(u32 row, const RaiderTag& tag);
    void write_raider_tag(u32 row, nbt::Writer& w, bool all) const;
    void vindicator_step(MobTick& t);
    void mob_named(u32 row);
    // ---- raids and patrols (server/mobs/raids.hpp: what a raid is; raids.cpp; docs/conventions/raids.md).
    // What anybody asks: ServerLevel.getRaidAt, isRaided - the nearest raid that is active, within 96 blocks -, Raids.get.
    Raid* raid_at(proto::BlockPos pos) const;
    bool raided(proto::BlockPos pos) const { return raid_at(pos) != nullptr; }
    Raid* raid_by_id(i32 id) const;
    // ...and of a raider: a mob that thinks and is of a class of Raider's. Of anything else the answers are null, nought and no.
    struct RaiderOwn* raider_own(u32 row) const;
    i32 raid_id(u32 row) const;    // "getCurrentRaid() != null": not nought - of one that was stopped, too
    Raid* raid_of(u32 row) const;  // getCurrentRaid(), as long as that goes on or is over; null: it is of none, or was stopped
    bool has_active_raid(u32 row) const;  // hasActiveRaid
    bool has_raid(u32 row) const;         // hasRaid: it is of one, or one is about it
    bool may_join_raid(u32 row) const;    // Raids.canJoinRaid
    bool is_captain(u32 row) const;       // isCaptain: it leads, and has the banner on its head
    bool is_ominous_banner(const ItemStack& stack) const;
    bool wears_ominous_banner(u32 row) const;
    const ItemStack& ominous_banner() const;  // Raid.getOminousBannerInstance
    void give_ominous_banner(u32 row);
    mutable ItemStack ominous_banner_;  // (as it was first made, by this game's thread)
    // What a raider's class does, or what is done to it: Raider and PatrollingMonster.
    void finalize_raider(u32 row, SpawnReason reason);
    void raider_before(u32 row, ai::Mind& m);                       // aiStep, before Monster's
    void raider_hurt(u32 row);                                      // hurtServer, before all of it
    void raider_dies(u32 row, const entity::DamageSource& source);  // die, before LivingEntity's
    void raider_gone(u32 row);                                      // it is about to be no entity of this dimension any more
    bool raider_takes_banner(u32 slot, u32 item_slot);              // pickUpItem, of its raid's banner; false: it is not that
    void raider_picks_up(u32 slot, u32 item_slot);                  // ...of whatever lies there: else as any mob's
    void set_celebrating(u32 row, bool on);
    void set_patrol_leader(u32 row, bool leads);
    void set_patrol_target(u32 row, proto::BlockPos to);
    void find_patrol_target(u32 row, proto::BlockPos from);  // (from: where it is)
    void witch_goals_step(u32 row);                          // Witch.aiStep's first lines: its two target goals (goals_raid.cpp)
    // Raids.createOrExtendRaid: what comes of a player's raid omen, at the place it was had. Null: no raid.
    Raid* create_or_extend_raid(u32 pi, proto::BlockPos at);
    // ...and what a raid does by itself.
    Raid& add_raid(const KeptRaid& kept);
    void absorb_raid_omen(Raid& r, u32 pi);
    void stop_raid(Raid& r);
    void win_raid(Raid& r);
    void tick_raids();
    void tick_raid(Raid& r);
    void raid_bar(Raid& r);                                          // updateBossbar
    void raid_players(Raid& r);                                      // updatePlayers
    void raid_members(Raid& r);                                      // updateRaiders
    void enter_wave(Raid& r, i32 wave, u32 row, bool count_health);  // addWaveMob
    void join_raid(Raid& r, i32 wave, u32 row);
    void leave_raid(Raid& r, entity::Handle who, i32 wave, float its_health, bool forget_health);  // removeFromRaid
    void set_leader(Raid& r, i32 wave, u32 row);
    void drop_leader(Raid& r, i32 wave);
    bool find_wave_pos(const Raid& r, i32 tries, proto::BlockPos& out);  // findRandomSpawnPos
    u32 make_raider(u32 type, double x, double y, double z);
    void send_raider(Raid& r, i32 wave, u32 slot);
    void apply_raid_buffs(u32 slot, const Raid& r, i32 wave);
    void spawn_wave(Raid& r, proto::BlockPos at);  // spawnGroup
    void blow_raid_horn(const Raid& r, proto::BlockPos at);
    bool ticks_entities_at(proto::BlockPos pos) const;  // ServerLevel.isPositionEntityTicking
    bool chunks_about(i32 x, i32 z, i32 reach) const;   // LevelReader.hasChunksAt, of a square about a column
    template <class F>
    void raiders_in(const world::Aabb& area, F&& f);           // (goals_raid.cpp)
    proto::BlockPos on_the_ground(proto::BlockPos p) const;    // LevelReader.getHeightmapPos(MOTION_BLOCKING_NO_LEAVES, pos)
    proto::BlockPos village_middle(proto::BlockPos at) const;  // of createOrExtendRaid: the middle of what is held about a place
    void move_raid_centre(Raid& r);                            // moveRaidCenterToNearbyVillageSection
    void load_raids();
    void save_raids();
    std::vector<std::unique_ptr<Raid>> raids_;  // in the order they began; each stays where it is (its bar's address)
    i32 next_raid_id_ = 1;                      // Raids.nextId: the last that was given
    i32 raids_tick_ = 0;
    bool raids_changed_ = false;  // raids.bin is not what there is
    bool raids_on_ = true;        // the game rule `raids`
    // ---- what is neutral, and an enderman (server/mobs/mob_enderman.cpp)
    struct NeutralOwn* neutral_of(ai::Mind& mind);
    const struct NeutralOwn* neutral_of(const ai::Mind& mind) const;
    bool angry_at(u32 row, const ai::Mind& mind, u32 target) const;
    bool angry(const struct NeutralOwn& anger) const;
    void set_anger_end(u32 row, struct NeutralOwn& n, i64 end);
    bool valid_player_target(u32 who) const;
    void start_anger_timer(u32 row, struct NeutralOwn& anger);
    void refresh_universal_anger(u32 row, ai::Mind& mind);
    void stop_being_angry(u32 row, ai::Mind& mind);
    void update_persistent_anger(u32 row, ai::Mind& mind, bool stay_angry);
    void forgive_dead_player(u32 pi);
    void snap_mob(u32 row, double x, double y, double z);
    void enderman_set_target(u32 row, ai::Mind& mind, bool some);
    bool stared_at_by(u32 row, u32 pi) const;
    // LivingEntity.isLookingAtMe: a player whose look is within a cone about one of the heights (`cone` over the distance, if it
    // narrows with that), with nothing between - of a block what `shape` says is in the way.
    bool looking_at(u32 row, u32 pi, double cone, bool narrows, world::ClipBlock shape, std::span<const double> heights) const;
    bool enderman_teleport(u32 slot);
    bool enderman_teleport_towards(u32 slot, u32 target);
    // LivingEntity.randomTeleport: onto the first block below there that can be stood on, and is none of `avoid`.
    bool random_teleport(u32 slot, double x, double y, double z, bool particles, proto::gen::tag::Block avoid);
    bool enderman_teleport_to(u32 slot, double x, double y, double z);
    void enderman_dodge(u32 slot);
    void enderman_step(MobTick& t);
    bool enderman_hurt(u32 row, const entity::DamageSource& source, float damage);
    void enderman_drops(u32 row);
    void write_enderman_tag(u32 row, const ai::Mind& mind, nbt::Writer& w, bool all) const;
    void write_anger_tag(const ai::Mind& mind, nbt::Writer& w, bool all) const;
    void water_hurts(u32 row);
    bool persistent(u32 row) const;
    // What a monster's class reads of its tag (EntityTag's, copied before the rest of it is taken).
    struct MonsterTag {
        u16 monster = 0;
        i16 creeper_fuse = 30;
        i8 creeper_radius = 3;
        i32 affliction_time = 0, conversion_time = -1;
        i32 freezing_time = 0, frostbite_time = -1;  // ...and its second tracker's: a zombie's
        // NeutralMob.readPersistentAngerSaveData's: `anger_end_time`, the old `AngerTime`, `angry_at`.
        i64 anger_end = -1;
        i32 anger_time = 0;
        Uuid angry_at{};
        bool has_anger_end = false, has_anger_time = false, has_angry_at = false;
        i32 lifetime = 0;       // Endermite's `Lifetime`
        bool was_baby = false;  // (Entity.load of one that is in the world: it was a young one until now)
    };
    void monster_loaded(u32 row, const MonsterTag& tag);
    void enderman_loaded(u32 row, ai::Mind& mind, const MonsterTag& tag);
    void anger_loaded(u32 row, ai::Mind& mind, const MonsterTag& tag);
    void loaded_without_tag(u32 slot);
    // ---- a shulker, and what it shoots (server/mobs/mob_shulker.cpp)
    static world::Aabb shulker_progress_box(u32 dir, float from, float to, const double at[3]);
    world::Aabb shulker_box(u32 row) const;
    PoseSize shulker_size(u32 row) const;
    void shulker_sound(u32 row, u32 sound, float volume, float pitch);
    void set_raw_peek(u32 row, i32 amount);
    bool shulker_can_stay(u32 row, proto::BlockPos target, u32 face) const;
    u32 shulker_surface(u32 row, proto::BlockPos target) const;
    static void shulker_middle(double& x, double& y, double& z);
    void shulker_set_pos(u32 row, double x, double y, double z);
    bool shulker_teleport(u32 row);
    bool shulker_step(u32 slot, u32 row, ai::Mind& mind);
    bool shulker_peeks(u32 slot, u32 row, ai::Mind& mind);
    void shulker_look(MobTick& t);
    bool shulker_hurt(u32 row, const entity::DamageSource& source, float damage);
    void shulker_hit_by_bullet(u32 row);
    void write_shulker_tag(u32 row, nbt::Writer& w, bool all) const;
    u32 shoot_bullet(u32 owner, u32 target, u32 avoid_axis);
    void bullet_selects(u32 slot, u32 avoid_axis, u32 target);
    void tick_bullet(u32 slot, u32 row);
    bool hurt_bullet(u32 row);
    void write_bullet_tag(u32 slot, nbt::Writer& w) const;
    // ---- an endermite (server/mobs/mob_mites.cpp)
    void mite_tick(u32 row, ai::Mind& mind);
    void endermite_ages(u32 slot, u32 row, ai::Mind& mind);
    // ---- a silverfish (server/mobs/mob_mites.cpp)
    bool silverfish_hurt(u32 row, const entity::DamageSource& source, float damage);
    void wake_friends(MobTick& t);
    // InfestedBlock.infestedStateByHost of a host, hostStateByInfested of what is infested; kAir: it is not one.
    static world::BlockState infested_by_host(world::BlockState host);
    static world::BlockState host_by_infested(world::BlockState infested);
    // ---- what a hurt zombie calls (server/mobs/reinforcements.cpp)
    bool zombie_hurt(u32 row, const entity::DamageSource& source, float damage);
    void call_reinforcement(entity::Handle self, const entity::DamageSource& source);
    bool alive_player_within(double x, double y, double z, double range) const;
    // ---- a zombified piglin (server/mobs/mob_zombified_piglin.cpp)
    void zombified_piglin_set_target(u32 row, ai::Mind& mind, u32 target);
    void zombified_piglin_step(MobTick& t);
    // ---- a polar bear (server/mobs/mob_polar_bear.cpp)
    void polar_bear_step(MobTick& t);
    void set_standing(u32 row, bool standing);
    void polar_bear_warning(u32 row, ai::Mind& mind);
    void write_polar_bear_tag(u32 row, nbt::Writer& w, bool all) const;
    // ---- a blaze, and what it shoots (server/mobs/mob_blaze.cpp)
    void blaze_step(MobTick& t);
    void set_charged(u32 row, bool charged);
    void shoot_small_fireball(MobTick& t, const double direction[3]);
    double fireball_power(u32 row) const;
    void tick_fireball(u32 slot, u32 row);
    void fireball_hit_entity(u32 slot, u32 victim, const double at[3]);
    void fireball_hit_block(u32 slot, const world::ClipHit& hit, world::BlockState state);
    void set_mob_item(u32 row, u32 slot, ItemStack stack);
    void equip_from_table(u32 slot, const EquipmentTable& table);
    void drop_preserved_equipment(u32 row);
    // ---- what a mob takes up, and what a dispenser puts on (server/mobs/pickup.cpp)
    bool pick_up_loot(u32 slot);
    pickup::Bases pickup_bases(u32 slot) const;
    bool mob_picks_up(u32 slot, u32 lies, const pickup::Bases& bases);  // Mob.pickUpItem
    void take_item(u32 row, u32 lies, u32 count);                       // LivingEntity.take, and what is left of it
    void item_picked_up(u32 row, u32 lies);  // LivingEntity.onItemPickup: said by each pickUpItem while the stack lies there
    u32 equip_if_possible(u32 slot, const ItemStack& found, const pickup::Bases& bases);
    bool may_hold(u32 row, const ItemStack& stack) const;
    u32 first_item_in(u32 slot, const world::Aabb& area, bool (*takes)(const ItemStack& stack)) const;
    bool can_use_slot(u32 row, u32 slot) const;
    void equip_in_world(u32 row, u32 slot, ItemStack stack);
    void equip_heard(u32 row, u32 slot, const ItemStack& stack);
    void keep_equipped(u32 row, u32 slot);
    bool dispense_equipment(proto::BlockPos at, const ItemStack& stack);
    void living_in_block(proto::BlockPos at, std::vector<u32>& slots, bool led_too = false);
    // ---- a snow golem (server/mobs/mob_snow_golem.cpp)
    void snow_golem_throw(MobTick& t, u32 target);
    bool snow_golem_melts(u32 row) const;
    void snow_golem_step(u32 slot, u32 row);
    void shear_snow_golem(u32 row, const ItemStack& tool, u32 source = proto::cb::Sound::kSourcePlayers);
    // What a dispenser's shears do (server/mobs/shearing.cpp)
    bool shear_somebody(proto::BlockPos at, const ItemStack& tool);
    bool shears_ready(u32 row) const;
    void shear_copper_golem(u32 row, u32 source);
    void golem_built(u32 row, u32 weather);  // CopperGolem.spawn (mob_copper_golem.cpp)
    void mob_sheared(u32 slot, u32 pi);
    void write_snow_golem_tag(u32 row, nbt::Writer& w, bool all) const;
    // ---- an iron golem (server/mobs/mob_iron_golem.cpp)
    bool iron_golem_attack(MobTick& t, u32 target);
    bool iron_golem_hurt(u32 row, const entity::DamageSource& source, float damage);
    Used iron_golem_interact(u32 pi, u32 row, u32 hand, const ItemStack& held);
    void iron_golem_pushes(u32 row, u32 other);
    bool player_created(u32 row) const { return ents_.monster(row, entity::cold::kPlayerCreated); }
    void set_player_created(u32 row, bool created);
    void write_iron_golem_tag(u32 row, nbt::Writer& w, bool all) const;
    // ---- a camel, and what it is for being a horse (server/mobs/mob_camel.cpp); a camel husk is one
    PoseSize camel_size(u32 row) const;
    static PoseSize camel_size_in(bool lies, bool young);
    i64 camel_pose_time(u32 row) const;
    bool camel_in_transition(u32 row) const;
    bool camel_holds_still(u32 row) const;
    void set_camel_pose(u32 row, u32 pose);
    void camel_sit_down(u32 row);
    void camel_stand_up(u32 row);
    void camel_stand_up_instantly(u32 row);
    void camel_finalized(u32 row);
    void camel_made(ai::Mind& mind);
    void camel_size_changed(MobTick& t);
    bool camel_can_change_pose(const MobTick& t) const;
    void camel_gets_up_to_go(MobTick& t);
    void camel_step(MobTick& t);
    bool camel_tail(u32 row, const ai::Mind& mind, ai::Self& self);
    Used camel_interact(u32 pi, u32 row, u32 hand);
    void write_camel_tag(u32 row, nbt::Writer& w, bool all) const;
    phys::Kind kind_of(u32 slot, u32 row) const;
    void resize_body(u32 row, phys::Kind& kind) const;  // ...as large as it is now, and what goes by that (ClassHooks::body)
    // ---- who sits on whom (server/riding.cpp; docs/conventions/riding.md). The relation is the entity table's: read
    // ents_.riding (by slot) or these (by row; kNone: nobody). What changes it is start_riding and stop_riding alone. Either may
    // put somebody elsewhere, and what a dismount does may make or remove entities: ask for rows again behind them.
    //
    // Entity.startRiding(vehicle, force, sendEventAndTriggers), of its class: false, and nothing done, where it may not. `force`:
    // a tag, a command, an arrival - it is asked neither whether it wants to nor whether there is room.
    bool start_riding(u32 row, u32 vehicle, bool force = false, bool event = true);
    // Entity.stopRiding, of its class: what lives gets off to where its vehicle says (LivingEntity.dismountVehicle).
    void stop_riding(u32 row);
    void remove_vehicle(u32 row);    // Entity.removeVehicle: off, and where it is - as a player that is sent elsewhere
    void eject_passengers(u32 row);  // Entity.ejectPassengers: the last first
    void dismount_vehicle(u32 row, u32 vehicle);  // LivingEntity.dismountVehicle, of what it sat on until now
    // It goes, or its vehicle does (Entity.setRemoved): off, the one and the others. `leaves`: with its chunk, or to another
    // dimension - who sits on it goes with it, and nobody is put anywhere.
    void unride(u32 row, bool leaves = false);
    u32 removed_ = kNone;  // ...by slot, for as long as that takes (Entity.isRemoved): who sat on it is put beside where it was
    u32 vehicle_of(u32 row) const { return ents_.mounted(row) ? row_of_slot(ents_.riding.vehicle(ents_.slot[row])) : kNone; }
    u32 first_passenger(u32 row) const { return ents_.mounted(row) ? row_of_slot(ents_.riding.first(ents_.slot[row])) : kNone; }
    u32 row_of_slot(u32 slot) const { return slot == kNone ? kNone : ents_.by_slot(slot); }
    u32 passenger_count(u32 row) const {
        return ents_.mounted(row) ? static_cast<u32>(ents_.riding.passengers(ents_.slot[row]).size()) : 0;
    }
    bool is_passenger(u32 row) const { return ents_.mounted(row) && ents_.riding.vehicle(ents_.slot[row]) != kNone; }
    bool is_vehicle(u32 row) const { return passenger_count(row) != 0; }
    // isPassengerOfSameVehicle: whom nothing of the other's pushes, stops or hits.
    bool same_vehicle(u32 a, u32 b) const {
        return a == b || (ents_.mounted(a) && ents_.mounted(b) && ents_.riding.same_vehicle(ents_.slot[a], ents_.slot[b]));
    }
    bool can_ride(u32 row, u32 vehicle) const;           // Entity.canRide: not one that sneaks, or got off a moment ago
    bool can_add_passenger(u32 vehicle, u32 row) const;  // canAddPassenger: is there room for one more?
    // getControllingPassenger, of its class: who steers it - a player, a mob. driver_of: the player, if it is one: then the
    // vehicle is that client's to move (Entity.isClientAuthoritative), it has no velocity here, and a mob no mind. And
    // getControlledVehicle.
    u32 controlling_passenger(u32 row) const;
    u32 driver_of(u32 row) const {
        const u32 who = ents_.mounted(row) ? controlling_passenger(row) : kNone;
        return who < players_.size() ? who : kNone;
    }
    u32 controlled_vehicle(u32 row) const;
    // positionRider, of its class: who sits on it is where it sits. Of all of them, and of those on them (teleportPassengers):
    // behind whatever put it elsewhere.
    void position_rider(u32 vehicle, u32 row);
    void position_passengers(u32 row);
    void seat_of(u32 vehicle, u32 row, double at[3]) const;          // getPassengerRidingPosition
    void riding_position(u32 vehicle, u32 row, double at[3]) const;  // ...less getVehicleAttachmentPoint
    // getDismountLocationForPassenger, of its class; and what each of those asks: BlockGetter.getBlockFloorHeight (`climbs`: of
    // DismountHelper.nonClimbableShape), DismountHelper.canDismountTo - whoever finds a place in a pose is left in that pose.
    void dismount_location(u32 vehicle, u32 row, double at[3]);
    double floor_height(proto::BlockPos at, bool climbs = false) const;
    bool can_dismount_to(u32 row, const double at[3], u32 pose, float width = 0.0f) const;
    world::Who who_asks(u32 row) const;
    void dismount_to(u32 row, const double at[3]);  // dismountTo: a player's client is told, and its rotation kept
    // The tick of who sits on something is its vehicle's to begin (ServerLevel.tickPassenger): behind the vehicle's own, in
    // order. `slot`: a vehicle that has had its tick.
    void tick_passengers(u32 slot);
    void ride_tick(u32 vehicle, u32 row);
    void tick_still_mounts();    // ...of who carries somebody and has no tick here (kMoverNone): behind the pass
    void tick_steered_frozen();  // ...of what carries a player, in a game that stands (TickRateManager.isEntityFrozen)
    bool ticks_frozen(u32 row);  // ...is this one of those
    void tick_by_kind(u32 slot, u32 row, u8 kind);      // Entity.tick, by whose tick moves it
    void tick_out_of_turn(u32 slot, u32 row, u8 kind);  // ...of one that has it apart from its place in the pass
    u32 in_turn_ = kNone;                               // ...by slot, for as long as that takes (tick_count)
    void leave_underwater(u32 row);                     // LivingEntity.baseTick: off what nobody rides under water
    void rider_waits(u32 slot);  // who rides has no tick in this pass: its vehicle has none, or its chunk does not tick
    void riders_wait(u32 slot);  // ...and nobody on it, nor on those
    // Entity.setPos, of whatever it is: where others look for it goes with it. Nobody is told, and nothing is woken.
    void put_at(u32 row, double x, double y, double z);
    // Entity.propagateFallToPassengers: whoever sits on it falls as it did. (cause_fall_damage calls it: of a boat and a cart
    // too.)
    void fall_to_passengers(u32 row, double distance, float modifier, u32 type);
    void note_steered(u32 pi);          // ServerGamePacketListenerImpl.tickPlayer's end: what it steers, and where that is
    void tell_effects(u32 pi, u32 of);  // PlayerList.sendActiveEffects(of, its connection)
    // handlePlayerInput, handleMoveVehicle, and START_RIDING_JUMP, STOP_RIDING_JUMP, OPEN_INVENTORY of handlePlayerCommand.
    void on_player_input(u32 pi, u8 flags);
    void on_move_vehicle(u32 pi, const proto::sb::MoveVehicle& m);
    void on_riding_command(u32 pi, const proto::sb::PlayerCommand& c);
    void send_passengers(u32 pi, u32 vehicle);  // set_passengers, to one player
    // Entity.getKnownMovement and getKnownSpeed, of anybody: a player's is not its own while another steers what it sits on.
    u32 moves_as(u32 row) const;
    std::array<double, 3> known_movement(u32 row) const;
    std::array<double, 3> known_speed(u32 row) const;
    float loud_as_steered(u32 row, float own, float scale) const;
    void tell_own_attributes(u32 pi, u32 row);  // update_attributes, of what its client moves, or looks through
    // Entity.isPushable, of its class; Entity.push(Entity), of the class of `who`: "who.push(by)" - both are thrown apart, a boat
    // and a cart in ways of their own.
    bool pushable(u32 row) const;
    void push_by(u32 who, u32 by);
    void push_apart(u32 who, u32 by);  // ...of no class's own: what a boat's comes to, once it is that
    void stands_push(u32 slot);        // ArmorStand.pushEntities, of a cart that has had its tick
    // Level.getEntities(but, box, NO_SPECTATORS.and(Entity::isPushable)): whoever touches the box and can be pushed, but `but`
    // itself - slots, put behind `out`. (What a boat and a cart move into is stopped by them: walls_in.) pushables_by:
    // EntitySelector.pushableBy(<who is in the slot>), of those whom its team and theirs let it push. (A boat takes them in, a
    // cart too.)
    void pushables_in(const world::Aabb& box, u32 but, std::vector<u32>& out) const;
    void pushables_by(u32 slot, const world::Aabb& box, std::vector<u32>& out) const;
    // Who got off something a moment ago, and until which of its own ticks (tick_count) it gets on nothing
    // (Entity.boardingCooldown).
    struct Boarding {
        entity::Handle who;
        i32 until;
    };
    std::vector<Boarding> boarding_;
    std::vector<std::pair<entity::Handle, entity::Handle>> ride_stack_;  // tick_passengers': (vehicle, who), the next last
    std::vector<u32> still_mounts_;                                      // tick_still_mounts', by slot
    std::vector<u32> ride_roots_;                                        // tick_steered_frozen's, by slot
    // Mob.isSaddled: hasValidEquippableItemForSlot(SADDLE) - and of any slot (isWearingBodyArmor: of BODY).
    bool saddled(u32 row) const;
    bool wears_rightly(u32 row, u32 slot) const;
    // Equippable.equipOnTarget, of a stack that is put on by hand (equip_on_interact: a saddle, a harness, a nautilus' armor),
    // and Mob.attemptToShearEquipment: what shears take off again (server/mobs/put_on_others.cpp). Both are asked by
    // interact_on, for every mob: a class that lets the click pass has nothing to do for either.
    Used equip_on_target(u32 pi, u32 row, u32 hand);
    Used shear_equipment(u32 pi, u32 row, u32 hand);
    // What every tickRidden does with where its rider looks: "setRot(yRot, xRot); yRotO = yBodyRot = yHeadRot = getYRot()".
    void turn_ridden(u32 row, float yaw, float pitch);
    // ---- boats and carts (entity::is_boat, is_cart, of a type): what they share (server/entities/vehicles.cpp; VehicleEntity).
    // vehicle_made: one is in the table - by /summon, out of a chunk, out of an item -, and begins to tick. vehicle_gone: it is
    // to be removed (remove_entity calls it).
    void vehicle_made(u32 slot);
    void vehicle_gone(u32 slot);
    // VehicleEntity.hurtServer: it rocks, and breaks of forty - or at once, by a creative player (which leaves nothing) or where
    // its class says so (cart_breaks_of: shouldSourceDestroy). destroy_vehicle: destroy(level, source), of its class: gone, and
    // what it was made of dropped, with its name; a cart of TNT, and what is held behind a screen, have more to it
    // (cart_destroyed, drop_hold). vehicle_item: getDropItem.
    bool hurt_vehicle(u32 row, const entity::DamageSource& source, float damage);
    void destroy_vehicle(u32 row, const entity::DamageSource& source);
    static u32 vehicle_item(u32 type);
    // What one holds (ContainerEntity), by its slot: null, of one that holds nothing. unpack_hold: its loot table is rolled, for
    // `pi` or for nobody (unpackChestVehicleLootTable) - before anybody reads or takes. open_hold: its screen (a chest's three
    // rows, a hopper's five places; interactWithContainerVehicle). hold_changed: whoever has it open sees it, a comparator hears
    // of it. drop_hold: Containers.dropContents, where it stands.
    entity::BySlot<Hold> holds_;
    Hold& make_hold(u32 slot, u8 size);
    void unpack_hold(u32 slot, u32 pi = kNone);
    bool open_hold(u32 pi, u32 row);
    void hold_changed(u32 slot);
    void drop_hold(u32 slot);
    void hold_closed(entity::Handle of, u32 pi);  // stopOpen: `pi` looks into it no more
    void hold_gone(u32 slot);  // its entity is removed (remove_entity): screens close, and its Hold is let go of
    static void read_hold_tag(nbt::Tag tag, u8 size, HoldTag& out);
    void take_hold_tag(u32 slot, HoldTag&& tag);
    void write_hold_tag(u32 slot, nbt::Writer& w) const;

    struct EntityTag;  // (what the tag of anything says, below: `boat`, `cart`, `horse` of it are these files' own)
    // ---- boats (server/entities/boats.cpp): AbstractBoat and its four classes.
    entity::BySlot<Boat> boats_;
    void boat_made(u32 slot);  // vehicle_made's: its Boat - and of one with a chest its hold
    void boat_gone(u32 slot);  // vehicle_gone's: its Boat is let go of (its row is there still)
    // AbstractBoat.tick, all of it but who sits in it (tick_passengers comes behind it, and is not its to call) - and its parts:
    // what fire, lava and a cactus did to it (false: it is broken), the column of bubbles under it, the strokes of its paddles,
    // who is about it and gets in, or is pushed (true: somebody is). boat_stirs: is that, or anything else, to be seen to by one
    // that is at rest?
    void tick_boat(u32 slot, u32 row);
    bool boat_burnt(u32 slot, const Burnt& burnt);
    bool frost_of(u32 row, phys::Body& body);  // ...and of the frost of a boat and a cart
    void boat_bubbles(u32 slot);
    void boat_strokes(u32 slot);
    bool boat_meets(u32 slot);
    bool boat_stirs(u32 slot);
    world::Aabb boat_reach(u32 row) const;
    std::vector<u32> boat_near_;                 // (kept: what the last three ask fills it)
    std::vector<std::array<i32, 3>> boat_told_;  // ...and tick_boat, with the cells it is in beyond four
    Used boat_interact(u32 pi, u32 row, u32 hand);
    void boat_paddles(u32 pi, u32 row, bool left, bool right);  // handlePaddleBoat: of the boat `pi` steers
    void boat_pushed(u32 row, u32 by);                          // AbstractBoat.push(Entity)
    void boat_turns_rider(u32 row, u32 rider);                  // AbstractBoat.positionRider, behind Entity's
    bool boat_eyes_in_water(u32 row) const;                     // isEyeInFluid(WATER): then nobody gets in
    double dry_below(u32 vehicle) const;                        // modifyPassengerFluidInteractionBox: phys::World::fluid_from
    void boat_moved(u32 row);                                   // checkFallDamage's "lastYd", where its tick has not said it
    Used use_boat(u32 pi, const ItemStack& held, u32 hand);     // BoatItem.use
    // DispenseBehavior.DispenseResult: a behaviour did nothing, and the next is tried; it did nothing, and that is that (it
    // clicks); it is done.
    enum class Dispensed : u8 { kFailed, kStopped, kDone };
    Dispensed dispense_boat(proto::BlockPos pos, u32 facing, const ItemStack& stack);  // PlaceBoatDispenseBehavior
    u32 make_boat(u32 type, const double at[3], float yaw, const ItemStack& stack);
    bool boat_fits(const world::Aabb& box, u32 slot);
    static void read_boat_tag(u32 type, nbt::Tag tag, EntityTag& out);
    void take_boat_tag(u32 slot, BoatTag&& tag);
    void write_boat_tag(u32 row, nbt::Writer& w, bool all) const;

    // ---- carts (server/entities/minecarts.cpp): AbstractMinecart, OldMinecartBehavior, and the seven.
    entity::BySlot<Cart> carts_;
    void cart_made(u32 slot);
    void cart_gone(u32 slot);
    void tick_minecart(u32 slot, u32 row);
    Used cart_interact(u32 pi, u32 row, u32 hand);
    void cart_pushed(u32 row, u32 by);                                 // AbstractMinecart.push(Entity)
    static u32 cart_pick(u32 type);                                    // getPickResult
    u32 cart_direction(u32 row) const;                                 // getMotionDirection: a horizontal Direction
    bool cart_breaks_of(u32 row, const entity::DamageSource& source);  // shouldSourceDestroy
    bool cart_destroyed(u32 row, const entity::DamageSource& source);  // destroy, of who has its own (TNT); true: that was all
    Used use_minecart_on(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);  // MinecartItem.useOn
    // PlaceMinecartDispenseBehavior; false: dropped
    Dispensed dispense_minecart(proto::BlockPos pos, u32 facing, const ItemStack& stack);
    static void read_cart_tag(u32 type, nbt::Tag tag, EntityTag& out);
    void take_cart_tag(u32 slot, CartTag&& tag);
    void write_cart_tag(u32 row, nbt::Writer& w, bool all) const;
    // ...and what only that file, a detector rail, a hit and a fall ask for.
    bool cart_took(u32 slot, const double before[3], u32 pricks);  // what cactus, fire and lava took of it this tick
    void cart_takes_in(u32 slot, bool moved);                      // OldMinecartBehavior.pushAndPickupEntities
    void activate_cart(u32 slot, bool powered);                    // activateMinecart, of its class
    void cart_sucks(u32 slot, u32 row);                            // MinecartHopper.tryConsumeItems
    void show_cart_command(u32 row);                               // MinecartCommandBase.onUpdated
    bool put_cart(double x, double y, double z, const ItemStack& stack, u32 by);
    bool lights_tnt(const entity::DamageSource& source) const;  // MinecartTNT.damageSourceIgnitesTnt
    void light_cart(u32 row, const entity::DamageSource* source);
    u32 lit_by(const Cart& cart) const;
    void explode_cart(u32 row, double speed2, u32 cause);
    bool tnt_cart_shot(u32 row, const entity::DamageSource& source);  // hurtServer's own part; true: that was all
    bool tnt_cart_fell(u32 row, double distance);                     // causeFallDamage's; true: it is gone
    u32 cart_on_rail(proto::BlockPos pos, CartKind kind) const;       // DetectorRailBlock.getInteractingMinecartOfType: a row
    i32 cart_successes(u32 slot) const;                               // MinecartCommandBlock.getCommandBlock().getSuccessCount()
    std::vector<u32> cart_scratch_;                                   // slots: whom a cart met, what a hopper found

    // ---- what is ridden and is no horse (server/mobs/mounts.cpp): a pig, a strider, a camel and its husk.
    entity::BySlot<Steering> steering_;
    entity::BySlot<Dash> dashes_;
    // Its mobInteract, before what is there of it (mob_interact): a rider gets on, a saddle on it. kPass: ask the rest.
    Used mount_interact(u32 pi, u32 row, u32 hand);
    // LivingEntity.tickRidden, of its class: a player steers it, and it has no mind for as long. (What getRiddenInput and
    // getRiddenSpeed say is its client's: canSimulateMovement is false here.) A camel's is all of it, AbstractHorse's too.
    void mount_ridden(u32 row, u32 driver);
    // Camel.tick, behind super's (tick_living calls it): its dash ends, and what it waits for the next. True: it counts.
    bool mount_step(u32 slot, u32 row);
    void mount_gone(u32 slot);               // it is removed: its Steering, its Dash
    bool mount_eyes_in_lava(u32 row) const;  // isEyeInFluid(LAVA): then nobody gets on (a strider's canAddPassenger)
    void set_dashing(u32 row, bool on);
    // PlayerRideableJumping: canJump, handleStartJump(power 0..100), handleStopJump.
    bool mount_jumps(u32 row) const;
    void mount_jump(u32 row, i32 power);
    void mount_jump_ends(u32 row);
    Used use_food_on_stick(u32 pi, const ItemStack& held, u32 hand);  // FoodOnAStickItem.use
    // ...and a strider's own, ridden or not (server/mobs/mob_strider.cpp): the head and the tail of its tick, setSuffocating,
    // "isPanicking() || isBeingTempted()", and its finalizeSpawn (`row`: where it is behind it; kNone: gone).
    void strider_before(u32 slot, u32 row, const ai::Mind& m);
    bool strider_after(u32 slot, u32 row);
    void set_suffocating(u32 row, bool on);
    bool strider_quiet(u32 row, const ai::Mind& m) const;
    void finalize_strider(u32& row, SpawnGroup& group);

    // ---- who sits on a player's shoulders (server/mobs/shoulders.cpp; docs/conventions/taming.md, "On a shoulder"):
    // ServerPlayer's. A mob that sits there is no entity but a tag of the player's. empty_shoulders and tick_shoulders make
    // entities.
    void put_on_shoulder(u32 pi, u32 side, std::vector<u8> tag);  // setShoulderEntityLeft, setShoulderEntityRight; none: nobody
    bool sit_on_shoulder(u32 pi, u32 row);                        // ShoulderRidingEntity.setEntityOnShoulder; true: it sits there
    void empty_shoulders(u32 pi, const double* at = nullptr);     // removeEntitiesOnShoulder; `at`: where the player is by then
    void respawn_from_shoulder(u32 pi, std::span<const u8> tag, const double at[3]);  // respawnEntityOnShoulder
    void tick_shoulders(u32 pi);                                                      // handleShoulderEntities
    // Parrot's two that a shoulder asks as well, by whoever is heard (mob_parrot.cpp).
    bool imitate_nearby(u32 row);  // imitateNearbyMobs(level, entity)
    u32 parrot_says();             // getAmbient(level, random)
    std::vector<u32> imitated_;    // (imitate_nearby's: whom of those about it could do)

    // ---- whose it is, and what is tame (server/mobs/tame.cpp; docs/conventions/taming.md): OwnableEntity, TamableAnimal - whose
    // flags and owner are the entity's (entity::Cold::tame, owner). By row; none of
    // these makes or removes an entity but `tame_by`, `set_tame` and `feed_tame`, whose class may (its row again by slot).
    bool is_tame(u32 row) const { return ents_.tame_flag(row, entity::tame::kTame); }  // isTame
    bool sits(u32 row) const { return ents_.tame_flag(row, entity::tame::kSits); }     // isInSittingPose
    void set_sits(u32 row, bool on) { ents_.set_tame_flag(row, entity::tame::kSits, on); }
    bool told_to_sit(u32 row) const {  // isOrderedToSit
        const entity::Cold* c = ents_.cold(row);
        return c && c->told_to_sit;
    }
    void tell_to_sit(u32 row, bool on);                    // setOrderedToSit
    void set_tame(u32 row, bool tame, bool side_effects);  // setTame
    void tame_by(u32 row, u32 pi);                         // tame(player)
    bool try_to_tame(u32 row, u32 pi, u32 one_in);         // tryToTame: the draw, the hearts or the smoke; true: it is that one's
    void feed_tame(u32 row, u32 pi, u32 hand, float factor, float otherwise);  // feed
    void tame_eats(u32 row);                                                   // playEatingSound, of what may be tame
    void use_up_food(u32 row, u32 pi, u32 hand);  // Mob.usePlayerItem: with what the stack leaves behind (USE_REMAINDER)
    // ...who that is. owner_of: getOwner, of a horse too - where that one is here and lives; owned_by: isOwnedBy; elsewhere: it
    // is a player in another dimension (EntityReference.getEntity looks through all of them: docs/conventions/taming.md)
    entity::Ref owner_ref(u32 row) const;  // getOwnerReference
    u32 owner_of(u32 row);
    bool owned_by(u32 row, u32 who) const;
    const Roster::Row* owner_elsewhere(u32 row) const;
    u32 root_owner(u32 row);              // getRootOwner
    bool same_owner(u32 row, u32 other);  // "a.getOwner() == b.getOwner()": nobody's are the same, too
    bool allied(u32 row, u32 other);      // Entity.isAlliedTo
    bool considers_ally(u32 row, u32 other);
    // ...by its team, and an illager by what the other is: Entity.considersEntityAsAlly and AbstractIllager's
    bool sides_with(u32 row, u32 other) const;
    bool wants_to_attack(u32 row, u32 target, u32 owner);
    // ...how it keeps with them: unableToMoveToOwner, shouldTryTeleportToOwner, tryToTeleportToOwner
    bool kept_from_owner(u32 row);
    bool far_from_owner(u32 row);
    void teleport_to_owner(MobTick& t);
    bool can_teleport_to(const MobTick& t, proto::BlockPos pos) const;
    const float* malus_of(u32 row, const ai::Mind* mind) const;  // getPathfindingMalus: water is nothing while it follows
    // ...whose the young of two is ("if (isTame()) { baby.setOwnerReference(..); baby.setTame(true, true); }"), and
    // DyeColor.getMixedColor. (canMate is their class's: ClassHooks::may_mate.)
    void tame_offspring(u32 row, Offspring& young) const;
    u8 mixed_dye(u8 one, u8 other);
    static void read_tame_tag(nbt::Tag tag, entity::Cold& c);
    void tame_loaded(u32 row);
    void write_tame_tag(u32 row, nbt::Writer& w, bool all) const;
    void tell_owner_of_death(u32 row);  // TamableAnimal.die, ahead of LivingEntity's
    void say_to(const Note& note, std::span<const u8> message);
    // LivingEntity.setLastHurtMob, getLastHurtMob, getLastHurtMobTimestamp; getLastDamageSource(ticks), of its type alone
    void hurt_somebody(u32 row, u32 target);
    u32 last_hurt_mob(u32 row);
    i32 last_hurt_mob_tick(u32 row) const;
    const proto::gen::damage::Type* last_damage(u32 row, u64 within) const;

    // ---- horses (server/mobs/mob_horse.cpp): AbstractHorse and its classes (entity::is_horse, of a type), but a camel's own.
    // (What the class keeps beside its goals: HorseOwn, server/mobs/goals.hpp.) horse_made: one is in the table, before its tag
    // is read. horse_gone: it is to be removed.
    void horse_made(u32 slot);
    void horse_gone(u32 slot);
    Used horse_interact(u32 pi, u32 row, u32 hand);
    void horse_ridden(u32 row, u32 driver);  // AbstractHorse.tickRidden
    void horse_boarded(u32 row, u32 rider);  // addPassenger, behind Entity's: who gets on looks as it does
    float horse_stand_anim(u32 row) const;   // standAnimO: the rider's seat goes by it
    bool horse_jumps(u32 row) const;
    void horse_jump(u32 row, i32 power);
    void horse_jump_ends(u32 row);
    void open_horse_inventory(u32 pi, u32 row);  // openCustomInventoryScreen, of whoever has one that is no boat
    void open_mount_screen(u32 pi, u32 row);     // ...and that said yes: a class with a hook of its own for it calls this one
    bool dispense_chest(proto::BlockPos front);  // a dispenser's: onto a tame donkey, mule or llama that has none
    // ...what one is made with, and born with; whose kind goes with whose (canMate, getClass)
    void finalize_horse(u32 row, SpawnGroup& group);
    void randomize_horse(u32 row);
    static bool may_mate(u32 type, u32 other);
    static bool same_class(u32 type, u32 other);
    bool can_parent(u32 row) const;
    u32 horse_offspring_type(u32 row, u32 partner) const;
    void horse_offspring(u32 row, u32 partner, Offspring& young);
    void horse_born(u32 row, const Offspring& young);
    // ...its body (a camel's too): AbstractHorse.isImmobile, aiStep and tick, playStepSound's count, hurtServer,
    // causeFallDamage, dropEquipment; getAmbientSound; SkeletonHorse.getSwimSound, of one that walks under water (nought: as any)
    bool horse_immobile(u32 row) const;
    void horse_step(u32 row, ai::Mind& mind);
    i32 horse_gallops(u32 row);
    u32 horse_wades(u32 row);
    bool horse_hurt(u32 row, const entity::DamageSource& source, float damage);
    bool horse_fell(u32 row, double distance, float modifier, u32 type);
    void horse_drops(u32 row);
    u32 horse_voice(u32 row, u32 sound) const;
    void stand_if_possible(u32 row);
    void clear_standing(u32 row);
    void make_mad(u32 row);
    void modify_temper(u32 row, i32 amount);
    void tame_horse(u32 row, u32 pi);  // tameWithName
    bool horse_eats(u32 row, u32 pi, u32 item);
    // ...of one that may have a chest: it is put on by a hand (equipChest); its inventory is another (createInventory)
    void put_chest_on(u32 pi, u32 row, u32 hand);
    void renew_hold(u32 slot);
    // ...its screen (HorseInventoryMenu: Menu::Kind::kMount), of Player::open_entity
    u32 mount_columns(u32 row) const;
    void mount_containers(const Player& p, Containers& c);
    bool mount_menu_valid(u32 pi);
    void mount_gear_changed(u32 pi, u32 slot, u32 how);  // how: an Effect::Gear
    void close_mount_menus(u32 slot);
    static void read_horse_tag(u32 type, nbt::Tag tag, EntityTag& out);
    void take_horse_tag(u32 slot, HorseTag&& tag);
    void write_horse_tag(u32 row, nbt::Writer& w, bool all) const;
    // ...a skeleton horse that is a trap (SkeletonHorse.setTrap, SkeletonTrapGoal): four of them with a skeleton on each, once
    // somebody is near. skeleton_trap_at: ServerLevel.tickThunder's draw, of a bolt that is to come down at `pos` - true: one
    // waits there, and the bolt is only seen (LightningBolt.setVisualOnly). `on_rod`: what it comes down on is a lightning rod.
    bool skeleton_trap_at(proto::BlockPos pos, bool on_rod);
    u32 make_skeleton_trap(double x, double y, double z);
    void set_trap(u32 row, bool on);
    void spring_trap(u32 slot);
    u32 trap_rider(double x, double y, double z, float special);
    // ---- merchants (server/mobs/merchants.cpp, docs/conventions/trading.md): AbstractVillager, of a villager and a wandering
    // trader. merchant_class: null, of what is none. offers_of: getOffers - the first who asks has them made (updateTrades).
    // What it gives back is good until anything is made or anybody is asked for theirs. A map among them has to be looked for
    // first, some ticks: offers_due says that something is still to come, and offers_ready of a click whether to go on with it -
    // if not, the same click is done again when all is there. `talks`: whether vanilla would have it talked to in this click
    // (TALKED_TO_VILLAGER, which is its class's to say) - that is not one of who waits already, nor the one that is done again.
    entity::BySlot<Merchant> merchants_;
    static const MerchantClass* merchant_class(u32 type);
    item::Offers* offers_of(u32 row);
    bool offers_due(u32 row) const;
    bool offers_ready(u32 pi, u32 row, u32 hand, bool& talks);
    u32 merchant_asker(u32 row) const;  // whose click that is, if it is one still
    // update_trades: updateTrades of its class. add_offers: addOffersFromTradeSet(level, getOffers(), a row of
    // gen::trades::kSets, by whose numbers the jar's sets go with packs too). set_offers: setOffers, overriding what is due;
    // drop_offers: "offers = null" - the next who asks has new ones made.
    void update_trades(u32 row);
    void add_offers(u32 row, u32 set);
    void miss_due_offers(u32 row, i32 times);  // updateDemand, of what of them is still to come
    void set_offers(u32 row, item::Offers offers);
    void drop_offers(u32 row);
    // tradingPlayer: its row, kNone. set_trading_player(row, kNone) ends the trade: the screen of who traded is shut by the next
    // look at it (AbstractVillager.stillValid).
    u32 trading_player(u32 row) const;
    bool is_trading(u32 row) const { return trading_player(row) != kNone; }
    void set_trading_player(u32 row, u32 pi);
    // openTradingScreen(player, getDisplayName(), level), of whom setTradingPlayer was said to. show_offers: they are other than
    // its trading player was told - the result is made anew (MerchantMenu.updateSellItem) and all of them are sent again.
    void open_trading_screen(u32 pi, u32 row);
    void show_offers(u32 row);
    void send_offers(u32 pi, u32 row);
    void merchant_containers(const Player& p, Containers& c);
    bool merchant_menu_valid(u32 pi) const;
    void merchant_menu_closed(entity::Handle of, u32 pi);
    void on_select_trade(u32 pi, i32 selection);
    void merchant_traded(u32 pi, u32 offer);  // notifyTrade, of what the menu sold
    void merchant_heard(u32 pi, bool valid);  // notifyTradeUpdated
    i32 unhappy_counter(u32 row) const;       // getUnhappyCounter, and setUnhappyCounter: its head shakes for so long
    void set_unhappy_counter(u32 row, i32 ticks);
    ItemStack* merchant_inventory(u32 row);  // getInventory: its eight
    void draw_due_offers(u32 slot);
    u32 draw_offers(u32 row, u32 set);
    struct MapWork;  // (a search for where a map leads: below, with the maps)
    void merchant_map_found(MapWork& work);
    void take_merchant_tag(u32 row, MerchantTag&& tag);
    void write_merchant_tag(u32 row, nbt::Writer& w, bool all) const;
    void merchant_gone(u32 slot);  // it is to be removed: its screen shuts, its search is given up
    // ...and what a villager says of itself there (server/mobs/villager.hpp; its row of kMerchants)
    void villager_update_trades(u32 row);
    void villager_trades_updated(u32 row);
    void villager_rewards(u32 row, const item::Offer& sold);
    i32 villager_level(u32 row) const;
    i32 villager_xp(u32 row) const;
    // ...and the wandering trader (server/mobs/mob_wandering_trader.cpp): what it sells and what a trade is worth (its row of
    // kMerchants), how long it stays yet (getDespawnDelay), and where and for how long whoever brought it sends it.
    void trader_update_trades(u32 row);
    void trader_rewards(u32 row, const item::Offer& offer);
    i32 trader_stays(u32 row) const;
    void trader_sent(u32 row, i32 ticks, proto::BlockPos to);
    // ---- llamas (server/mobs/mob_llama.cpp): what they are beside horses - they spit, they walk one behind the other, a
    // trader's goes by itself -, and what they spit (LlamaSpit: kShotSpit)
    void llama_made(ai::Mind& mind);
    void llama_spit(MobTick& t, u32 target);
    u32 traders_lead(u32 row) const;  // the wandering trader that leads it; kNone
    void trader_llama_step(u32 row, ai::Mind& mind);
    void skeleton_trap_waits(u32 row, ai::Mind& mind);
    bool horse_under_way(u32 row, const ai::Mind& mind) const;
    void tick_spit(u32 slot, u32 row);
    void spit_hit_entity(u32 slot, u32 victim);
    bool touches_air(const world::Aabb& box) const;
    std::vector<entity::Handle> caravan_;  // LlamaFollowCaravanGoal's: the llamas about it

    // How many there are of each entity type in the two grids the living are found in: whom nobody is after is
    // not looked for.
    std::vector<u32> type_counts_;
    void count_type(u32 type, i32 by) {
        if (type_counts_.size() <= type) type_counts_.resize(proto::gen::entity_type::kCount);
        type_counts_[type] += static_cast<u32>(by);
    }
    u32 type_count(u32 type) const { return type < type_counts_.size() ? type_counts_[type] : 0; }
    void store_self(u32 row, const ai::Self& self);
    void mind_hurt(u32 row);
    void mind_attributes(u32 row);
    void paths_near(proto::BlockPos pos, world::BlockState old, world::BlockState now);
    // Who is near (docs/conventions/mob-ai.md, "What a goal may ask"): the players within two chunks of a
    // chunk - whoever is within 32 blocks of anything in it is one of them - found once a tick a chunk that
    // asks, and whether any is within eight. It holds at whatever time of a loop it is asked for: a player who comes,
    // goes, enters another chunk, is out of the level (flag::kGone), is back in it or changes its game mode makes every
    // list void (forget_near).
    struct Near {
        std::span<const u32> players;  // their rows
        bool within8;
        bool awake;  // one is within awake_chunks_ of it - who watches and who is dead too
    };
    Near players_near(i32 cx, i32 cz);
    void forget_near() { near_tick_ = ~0ull; }
    // TargetingConditions, of what the goals that are built ask.
    struct Targeting {
        double range = -1.0;  // below nought: any
        bool combat = false, line_of_sight = true, test_invisible = true;
    };
    bool can_be_seen(u32 row) const;  // LivingEntity.canBeSeenByAnyone
    bool can_target(const MobTick& t, u32 target, const Targeting& how);
    bool has_line_of_sight(const MobTick& t, u32 target);
    double visibility_percent(u32 target, u32 by_type) const;
    template <class Selector>
    u32 nearest_player(const MobTick& t, const Targeting& how, double x, double y, double z, Selector&& selector);
    float walk_target_value(u32 mob, proto::BlockPos pos) const;
    // ---- the end (server/end/; docs/conventions/end.md): what its parts ask of each other. `row`s are asked for again by
    // their handle after any of these that may hurt, make or take away.
    // The fight (server/end/fight.cpp: EnderDragonFight, ServerLevel.getDragonFight) is the end's alone, where its generator
    // made it; in every other world there is none, and these answer as vanilla does where it is null.
    bool has_dragon_fight() const;
    bool fights_with(u32 row) const;        // EnderDragon.dragonFight != null: this dragon is the fight's own
    i32 alive_crystals() const;             // aliveCrystals(), as last counted; 0: no fight
    bool dragon_was_killed_before() const;  // hasPreviouslyKilledDragon(); false: no fight
    void fight_sees_dragon(u32 row);        // updateDragon: the bar has its health and its name
    void fight_dragon_killed(u32 row);      // setDragonKilled: the portal, a gateway, the egg
    // EndCrystal.onDestroyedBy: the crystal that had this UUID and stood in the block `at` is out of the level - or is about to
    // be, and is counted still (kill_crystal).
    void crystal_destroyed(entity::Handle crystal, const Uuid& id, proto::BlockPos at, const entity::DamageSource& source);
    void try_respawn_dragon();  // tryRespawn: a crystal was put down
    // ...and what the fight does by itself.
    void begin_fight();
    void tick_fight();
    void save_fight();
    // TicketType.DRAGON: the chunks this many about the middle of the end are held while somebody is near. Vanilla's ticket
    // reaches nine and has the chunks within eight run their scheduled ticks, those within seven their entities'; here a chunk
    // runs any only with two about it in the world.
    static constexpr i32 kArenaHeld = 10, kArenaBlocks = 8, kArenaEntities = 7;
    bool arena_holds(i32 cx, i32 cz) const {  // ...or while a crystal waits for them (try_respawn_dragon)
        return UNLIKELY(fight_ != nullptr) && (fight_->held || fight_->asked) && std::abs(cx) <= kArenaHeld &&
               std::abs(cz) <= kArenaHeld;
    }
    bool arena_runs(i32 cx, i32 cz) const { return arena_holds(cx, cz) && fight_->held; }
    bool portal_chunks_here();
    void hold_arena(bool on);
    bool arena_loaded();
    bool load_fight();
    void fight_changed();
    void save_with_fight(i32 x0, i32 z0, i32 x1, i32 z1);
    bool dragon_kept(u64 chunk, bool there, bool newest = true);
    void keep_fight();
    void tend_kept_dragon();
    bool may_be_written(u64 chunk);
    bool dragon_is_kept();
    bool chunk_written(u64 chunk);
    void scan_fighters();
    void scan_for_dragon();
    void find_or_create_dragon();
    bool create_dragon();
    u32 dragon_here() const;
    void count_crystals();
    void reset_spike_crystals();
    void set_respawn_stage(RespawnStage stage);
    void respawn_tick(std::vector<entity::Handle>& crystals, i32 time);
    void remake_spike(const worldgen::EndSpike& spike);
    void abort_respawn();
    void respawn_dragon(std::vector<Uuid> crystals);
    void have_chunks_about(i32 x, i32 z);
    void spawn_exit_portal(bool active);
    void spawn_gateway();
    bool active_exit_portal() const;
    struct PodiumMatch;
    bool find_exit_portal(PodiumMatch& match);
    bool podium_at(proto::BlockPos from, PodiumMatch& match) const;
    std::unique_ptr<DragonFight> fight_;  // null: this dimension has none (begin_fight)
    // The dragon (server/end/dragon.cpp: EnderDragon, its parts and its phases).
    u32 spawn_dragon(double x, double y, double z, float yaw, u8 phase);  // its row; kNone: there is no room for one
    // EnderDragon.hurt(level, part, source, damage)
    bool hurt_dragon(u32 row, u32 part, const entity::DamageSource& source, float damage);
    // EnderDragon.onCrystalDestroyed: `crystal`, which was at `at` and is gone, may have been the one that mended it.
    void dragon_lost_crystal(u32 row, entity::Handle crystal, proto::BlockPos at, const entity::DamageSource& source);
    // Level.getEntityOrPart, of a number that a client names and that nobody here has (named_by): the dragon it is a part of, and
    // which part. kNone: nobody's.
    u32 part_named_by(u32 pi, i32 id, u32& part) const {
        return UNLIKELY(players_[pi].changing_dimension) ? kNone : ents_.dragon_of_part(id, part);
    }
    // Entity.hurtServer, of an entity - or of a part of a dragon (EnderDragonPart.hurtServer), where `part` is one.
    bool hurt_part(u32 row, u32 part, const entity::DamageSource& source, float damage);
    world::Aabb dragon_part_box(u32 row, u32 part) const;
    // Level.getEntities(except, area), of the parts that any dragon has there: `f(row, part)`. (Of the dragon that asks: none.)
    template <class F>
    void parts_in(const world::Aabb& area, F&& f) const {
        for (const std::unique_ptr<Dragon>& d : dragons_)
            for (u32 part = 0; part < dragon_part::kCount; ++part)
                if (world::intersects(area, phys::dragon_part_box(d->body, part))) f(ents_.by_slot(d->slot), part);
    }
    // ...what is its own.
    friend struct DragonPhases;
    Dragon& dragon_of(u32 row) const { return *dragons_[static_cast<u32>(ents_.fuse[row])]; }  // (of a row that is a dragon)
    void dragon_made(u32 slot);
    void dragon_gone(u32 slot);
    void tick_dragon(u32 slot, u32 row);
    bool dragon_ai(u32 slot, u32 row, Dragon& d);
    void dragon_mends(u32 row, Dragon& d);
    void dragon_strikes(entity::Handle self, const world::Aabb& area, bool wings);
    bool dragon_breaks(const world::Aabb& box);
    void dragon_dying(u32 row);
    bool dragon_tick_death(u32& row);
    void kill_dragon(u32 row);
    i32 dragon_crystals(u32 row) const;
    bool dragon_has_line_of_sight(u32 row, const double (&to)[3]) const;
    struct DragonTag {  // what EnderDragon saves of itself
        bool has_phase = false;
        i32 phase = 0, death_time = 0;
        float sitting_damage = 0;
    };
    void dragon_loaded(u32 row, const DragonTag& tag);
    void write_dragon_tag(u32 row, nbt::Writer& w) const;
    std::vector<std::unique_ptr<Dragon>> dragons_;  // where one is among them: its row's `fuse`
    std::vector<u32> dragon_scratch_;
    std::vector<entity::Handle> dragon_struck_;
    // Whether a search of `area` misses it though their boxes touch (in_search): a dragon's, which is that wide, and
    // that of one whose class says how large it is, which may be. (Nothing else that is looked for reaches two blocks to a side.)
    bool out_of_sections(u32 row, const world::Aabb& area) const {
        return UNLIKELY(ents_.type[row] == proto::gen::entity_type::kEnderDragon || sized_by_class(ents_.type[row])) &&
               !in_search(row, area);
    }
    bool silent(u32 row) const {  // Entity.isSilent
        const entity::Cold* c = ents_.cold(row);
        return c && (c->bits & entity::cold::kSilent);
    }
    // The crystals (server/end/crystals.cpp: EndCrystal). `beam`: DATA_BEAM_TARGET, null: none.
    u32 spawn_crystal(double x, double y, double z, float yaw, bool show_bottom, const proto::BlockPos* beam, bool invulnerable);
    void set_beam_target(u32 row, const proto::BlockPos* beam);
    void crystals_in(const world::Aabb& box, std::vector<u32>& rows) const;  // getEntitiesOfClass(EndCrystal.class, box)
    void set_crystal_invulnerable(u32 row, bool on);
    void crystal_made(u32 slot);
    void tick_crystal(u32 slot, u32 row);
    bool hurt_crystal(u32 row, const entity::DamageSource& source);
    void kill_crystal(u32 row);
    Used use_end_crystal(u32 pi, const proto::sb::UseItemOn& u);
    void write_crystal_tag(u32 row, nbt::Writer& w) const;
    // ---- clouds (server/entities/clouds.cpp: AreaEffectCloud), and what the dragon spits (DragonFireball).
    // What one is made with - the setters vanilla calls before addFreshEntity; the defaults are the class's.
    struct CloudSpec {
        double x = 0, y = 0, z = 0;
        entity::Handle owner = 0;  // setOwner; 0: nobody's -
        entity::Ref away;          // ...or somebody's who is not in this dimension (Game::owner_away)
        float radius = 3.0f, radius_on_use = 0.0f, radius_per_tick = 0.0f;
        i32 duration = -1, wait = 20, reapplication = 20, duration_on_use = 0;
        float duration_scale = 1.0f;          // setPotionDurationScale
        u32 particle = kNone;                 // setCustomParticle: a particle type; kNone: made of its effects' colour
        float particle_power = 1.0f;          // ...of one that has a power (PowerParticleOption: dragon_breath)
        ItemStack potion;                     // setPotionContents, as the stack that carries them; empty: none
        std::vector<entity::Effect> effects;  // addEffect: what it gives beside its potion's
    };
    u32 spawn_cloud(const CloudSpec& made);  // its row; kNone: there is no room for one
    // What a cloud's class saves of it (AreaEffectCloud.addAdditionalSaveData), and so what there is of one beside its row of the
    // entity table - which has what is shown: how wide it is, whether it waits, the particle.
    struct CloudState {
        i32 age = 0;  // Entity.tickCount, which this class saves
        i32 duration = -1, wait = 20, reapplication = 20, duration_on_use = 0;
        float radius_on_use = 0.0f, radius_per_tick = 0.0f;
        float duration_scale = 1.0f;  // potionDurationScale
        entity::Ref owner;
        ItemStack potion;  // potionContents, as those of a stack; empty: PotionContents.EMPTY
        Particle custom;   // customParticle
    };
    struct CloudTag {
        CloudState state;
        float radius = 3.0f;
    };
    struct Cloud : CloudState {
        u32 slot = 0;
        // What its potion gives, for as long as that is here (forEachEffect by the scale), and which effects those are.
        std::vector<entity::Effect> gives;
        u64 effects = 0;
        // Who was reached (victims), and at what age of its they may be again.
        struct Victim {
            entity::Handle who;
            i32 until;
        };
        std::vector<Victim> victims;
    };
    std::vector<Cloud> clouds_;
    std::vector<u32> cloud_of_slot_;  // by entity slot: its place in clouds_, kNone for what is none
    std::vector<entity::Handle> cloud_near_;
    bool is_cloud(u32 slot) const { return slot < cloud_of_slot_.size() && cloud_of_slot_[slot] != kNone; }
    u32 add_cloud(Uuid uuid, double x, double y, double z, float yaw, float pitch);
    void remove_cloud(u32 slot, bool told = false);
    void load_cloud(u32 slot, CloudTag&& tag);
    static bool read_cloud_tag(nbt::Tag tag, CloudTag& out, std::string& why);
    void write_cloud_tag(u32 slot, nbt::Writer& w) const;
    void cloud_contents(Cloud& c);
    void tick_cloud(u32 slot, u32 row);
    bool cloud_shrinks(u32 slot, float by, float& radius);
    void creeper_cloud(u32 row);
    void dragon_fireball_hit(u32 slot);
    // ---- what an evoker lets come out of the ground (server/mobs/evoker_fangs.cpp: EvokerFangs), by entity slot
    struct Fangs : fangs::Life {
        entity::Ref owner;  // owner: whose they are
    };
    struct FangsTag {  // ...and what is kept of one: `Warmup`, `Owner`
        i32 warmup = 0;
        entity::Ref owner;
    };
    entity::BySlot<Fangs> fangs_;
    void fangs_made(u32 slot);
    void cast_fangs(double x, double y, double z, float yaw, i32 warmup, u32 owner);
    void tick_fangs(u32 slot, u32 row);
    void fangs_bite(u32 slot);
    static FangsTag read_fangs_tag(nbt::Tag tag);
    void load_fangs(u32 slot, const FangsTag& tag);
    void write_fangs_tag(u32 row, nbt::Writer& w) const;
    // ---- what hangs over an ominous trial spawner's players (server/entities/item_spawners.cpp: OminousItemSpawner). Its stack
    // is in its row of the entity table.
    struct ItemSpawnerTag {
        ItemStack stack;
        i64 after = 0;  // spawnItemAfterTicks
    };
    struct ItemSpawner {
        u32 slot;
        i64 after;
    };
    std::vector<ItemSpawner> item_spawners_;
    std::vector<u32> item_spawner_of_slot_;  // by entity slot: its place in item_spawners_, kNone for what is none
    bool is_item_spawner(u32 slot) const { return slot < item_spawner_of_slot_.size() && item_spawner_of_slot_[slot] != kNone; }
    u32 add_item_spawner(Uuid uuid, double x, double y, double z, float yaw, float pitch);
    void spawn_item_spawner(double x, double y, double z, const ItemStack& stack, i32 after);
    void remove_item_spawner(u32 slot, bool told = false);
    static bool read_item_spawner_tag(nbt::Tag tag, ItemSpawnerTag& out, std::string& why);
    void load_item_spawner(u32 slot, ItemSpawnerTag&& tag);
    void write_item_spawner_tag(u32 slot, nbt::Writer& w) const;
    void tick_item_spawner(u32 slot, u32 row);
    void item_spawner_lets_go(u32 slot, proto::BlockPos at);
    // BottleItem.use, PotionItem.useOn (server/items/bottles.cpp)
    Used use_bottle(u32 pi, u32 hand);
    Used use_potion_on(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    void water_into_mud(proto::BlockPos splash_at, proto::BlockPos ground);
    bool dispense_bottle(proto::BlockPos front, ItemStack& filled);
    bool dispense_potion(proto::BlockPos pos, proto::BlockPos front, const ItemStack& stack);
    // new DragonFireball(level, dragon, direction), put at `from` and let go; its row, kNone: there is no room for one.
    u32 shoot_dragon_fireball(u32 dragon, const double from[3], const double direction[3]);
    // ---- boss bars (server/boss_bars.cpp: ServerBossEvent)
    void bar_add(BossBar& bar, u32 pi);     // addPlayer: shown to it, where the bar is visible; one that has it is told nothing
    void bar_remove(BossBar& bar, u32 pi);  // removePlayer
    void bar_remove_all(BossBar& bar);      // removeAllPlayers
    void bar_progress(BossBar& bar, float progress);
    void bar_name(BossBar& bar, std::span<const u8> name);
    void bar_style(BossBar& bar, u8 color, u8 overlay);
    void bar_properties(BossBar& bar, bool darkens_screen, bool plays_music, bool makes_fog);
    void bar_visible(BossBar& bar, bool visible);
    static u8 bar_properties_of(const BossBar& bar);
    static proto::cb::BossEvent bar_event(const BossBar& bar, u8 operation);  // (proto::cb::BossEvent::Operation)
    void bar_send(const BossBar& bar, u32 pi, u8 operation);
    void bar_tell(const BossBar& bar, u8 operation);
    bool bar_joins(BossBar& bar, u32 pi);
    bool bar_parts(BossBar& bar, u32 pi);
    void bar_unseen(const BossBar& bar);
    void leave_bars(u32 pi);
    void drop_from_bars(u32 pi);
    std::vector<BossBar*> shown_bars_;  // those that somebody sees: who goes is taken off each
    // The bar a mob has of its own (WitherBoss.bossEvent), by its slot, for as long as it is here; and who has come to see such a
    // one or sees it no more since the last loop (ClassHooks::seen).
    std::unordered_map<u32, std::unique_ptr<BossBar>> mob_bars_;
    void ask_who_sees();
    void tell_seen();
    // ---- the bars of /bossbar (server/commands/bossbar.cpp): this game's copy of them all (server/custom_bars.hpp; docs/
    // conventions/dimensions.md, "What everyone hears"), and each as its own players are shown it.
    CustomBars custom_bars_;
    std::unordered_map<Uuid, std::unique_ptr<BossBar>, UuidHash> custom_shown_;
    void load_bars(const CustomBars& kept);
    BossBar& shown_of(const CustomBar& bar);
    void bar_gone(const Uuid& uuid);
    void bar_changed(const CustomBar& bar, Setting what);
    void hear_bar(std::span<const u8> record);
    void tell_bar(Setting what, const Uuid& key, std::span<const u8> value);
    void write_bar(CustomBar& bar, Setting what, i64 number);
    void bars_for(u32 pi);
    void bars_seen(u32 pi, std::vector<BarSeen>& out);
    void follow_bars(u32 pi, std::span<const BarSeen> seen, base::ByteBuf& to);
    void suggest_bars(std::string_view typed, std::vector<std::string>& out) const;
    std::vector<text::Text> bar_players_online(const CustomBar& bar) const;
    i32 run_bossbar(cmd::Invocation& in);

    // ---- where a mob may spawn (server/mobs/spawn_rules.cpp; docs/conventions/spawning.md): SpawnPlacements and what
    // a mob's classes say of a place, by the tables of its type.
    bool spawn_position_ok(u32 type, proto::BlockPos pos) const;
    proto::BlockPos top_spawn_pos(u32 type, const world::Chunk& c, i32 x, i32 z) const;
    bool dark_enough_to_spawn(proto::BlockPos pos);
    bool check_spawn_rules(u32 type, SpawnReason why, proto::BlockPos pos);
    bool spawn_no_collision(SpawnReason why, const world::Aabb& box) const;
    bool spawn_box_free(u32 type, SpawnReason why, double x, double y, double z) const;
    bool mob_may_spawn(u32 type, SpawnReason why, double x, double y, double z, bool rules = true,
                       const PoseSize* size = nullptr);
    float spawn_walk_value(u32 type, proto::BlockPos at) const;
    bool spawn_unobstructed(const world::Aabb& box) const;
    bool sees_sky_from_below_water(proto::BlockPos pos) const;
    bool survival_player_within(double x, double y, double z, double range) const;
    float slime_surface_chance(proto::BlockPos pos) const;
    // SpawnUtil.trySpawnMob: a mob somewhere about a place, on the first ground there is in a column that is drawn. Its slot;
    // kNone: no try found a place (server/mobs/custom_spawners.cpp).
    u32 try_spawn_mob(u32 type, SpawnReason why, proto::BlockPos start, i32 attempts, i32 xz, i32 y, SpawnStrategy strategy,
                      bool check_collisions);
    // ---- the custom spawners (server/mobs/custom_spawners.*): ServerLevel.tickCustomSpawners, one function each.
    void tick_custom_spawners(bool enemies);
    void tick_phantom_spawner(bool enemies);
    void tick_patrol_spawner(bool enemies);
    bool patrols_come_to(proto::BlockPos pos) const;
    bool spawn_patrol_member(proto::BlockPos at, bool leads);
    void tick_cat_spawner(bool enemies);
    void tick_village_siege(bool enemies);
    bool set_up_siege();            // tryToSetupSiege (server/mobs/village_siege.cpp)
    bool siege_pos(double out[3]);  // findRandomSpawnPos
    void send_siege_zombie();       // trySpawn
    void tick_trader_spawner(bool enemies);
    CustomSpawners custom_spawners_;
    // EntityType.spawn(level, pos, reason): one of a type at the foot of a block, turned any way, finished and heard. Its slot.
    // (`exactly`: it is put there behind that, and is there as far as anybody sees: SummonEntityEffect.)
    u32 spawn_type(u32 type, proto::BlockPos at, SpawnReason why, const double* exactly = nullptr);
    // ---- villages (docs/conventions/villages.md): what the points of interest say (poi_).
    // ServerLevel.sectionsToVillage, isCloseToVillage, isVillage.
    i32 sections_to_village(proto::BlockPos pos) const { return poi_.sections_to_village(world::poi::section_of(pos)); }
    bool close_to_village(proto::BlockPos pos, i32 sections) const {
        return sections <= world::poi::kMaxVillageDistance && sections_to_village(pos) <= sections;
    }
    bool is_village(proto::BlockPos pos) const { return close_to_village(pos, 1); }
    std::vector<u32> village_rows_;                         // whom a golem's stroll draws from, a cats' spawner counts...
    std::vector<world::poi::SectionPos> village_sections_;  // ...and the sections a stroll draws from: kept for their room
    void load_poi();
    void save_poi();
    void tend_poi_file();
    void finish_poi();
    // PoiManager.release, of a place of whichever dimension: if one of `held` is there still.
    void release_place(const ai::Place& at, world::poi::Types held);
    void on_place_free(const Note& note);
    std::vector<world::poi::Record> poi_found_;  // (scratch: what a villager's search of it has found)
    // How often a villager was given a workplace, a trade or a brain that remembers one: whoever watches for somebody at its own
    // looks again when it is another (PoiCompetitorScan: server/mobs/villager_places.cpp).
    u32 jobs_given_ = 0;
    // ---- natural spawning (server/mobs/spawning.cpp): NaturalSpawner, a tick - and a chunk that is new.
    void tick_spawning();
    void count_inhabited();
    double spawn_energy(proto::BlockPos pos, double charge);
    std::vector<SpawnCharge> spawn_charges_;  // of this tick, once something that costs was tried
    bool spawn_charges_known_ = false;
    u32 spawn_first_new_ = 0;  // the first row of what this tick makes itself
    void move_spawn_area(bool had, i32 old_cx, i32 old_cz, bool has, i32 cx, i32 cz);
    void spawn_pending_chunks();
    void spawn_generation_mobs(world::Chunk& c);
    // ...and who lives in a structure of it (server/mobs/structure_mobs.cpp).
    void make_generated_entities(const world::Chunk& c, base::ByteBuf& left);
    bool make_generated_entity(nbt::Tag tag, u32* made = nullptr);
    void spawn_category_at(u32 category, world::Chunk& chunk, proto::BlockPos start);
    u32 spawn_row(u32 biome) const;
    const proto::gen::spawning::List* spawns_at(const world::Chunk& c, u32 category, proto::BlockPos pos, u32 biome) const;
    void build_spawn_grid();
    u32 spawn_grid_head(i32 gx, i32 gz) const;
    void spawn_near(SpawnArea::Cell& cell);
    double nearest_spawn_player(double x, double y, double z) const;
    SpawnArea spawn_area_;
    // The categories that are tried: of which something may come in a chunk that has been here (natural_categories, as each
    // enters the world). Any other would be tried in every chunk on every tick, for nothing ever fills its cap - a bat's in the
    // nether.
    u32 spawn_categories_ = 0;
    u32 spawn_rows_ = 0;  // spawn_row
    u64 spawn_pass_ = 0;  // the ticks that spawned: what the grid and the lists below are of
    struct SpawnGridCell {
        i32 gx = 0, gz = 0;
        u32 head = 0;
        u64 pass = ~0ull;
    };
    std::vector<SpawnGridCell> spawn_grid_;  // the players that count, by the 256 blocks square they are in...
    std::vector<u32> spawn_next_;            // ...each cell a chain through here, by player
    std::vector<u32> spawn_near_;            // the lists SpawnArea::Cell::near_first names, of this tick
    std::vector<u16> spawn_local_;           // LocalMobCapCalculator: [player][category], of the categories that are open
    // The game rules spawn_mobs and spawn_monsters (/gamerule).
    bool spawn_mobs_ = true, spawn_monsters_ = true;
    bool spawning_monsters() const { return spawn_mobs_ && spawn_monsters_; }  // ServerLevel.isSpawningMonsters
    // ServerChunkCache.spawnEnemies: do monsters come by themselves? The answer of the above as it was when
    // MinecraftServer.updateMobSpawningFlags was called last - as the server starts, by a new difficulty and by the rule
    // spawn_monsters, but not by spawn_mobs: turned off, and on again after the difficulty was set, that brings the animals only.
    bool spawn_enemies_ = true;
    void update_mob_spawning_flags() { spawn_enemies_ = spawning_monsters(); }
    template <class Selector>
    u32 nearest_of(const MobTick& t, std::span<const unsigned short> types, const world::Aabb& area, const Targeting& how,
                   double x, double y, double z, Selector&& selector);
    template <class Of, class Selector>
    u32 nearest_where(const MobTick& t, Of&& of, const world::Aabb& area, const Targeting& how, double x, double y, double z,
                      Selector&& selector);
    // What an operator who asked is told of minds (debug_subscription_request: goal_selectors, entity_paths).
    void on_debug_subscription_request(u32 pi, const proto::sb::DebugSubscriptionRequest& r);
    void tell_minds();
    void tell_mind(u32 pi, u32 row, const ai::Mind& mind, u32 subscription, bool value);
    struct MindDebug {
        u32 goals = 0;      // goal_selectors as last told: the rows that ran...
        u32 absent = 0;     // ...and the rows that were not there
        u64 brain = 0;      // brains as last told: a hash of the dump
        u64 path = 0;       // entity_paths as last told: the search (PathDebug::id), 0 for none...
        u32 path_next = 0;  // ...how far along it the mob was, and getMaxDistanceToWaypoint
        float path_distance = 0;
        u16 viewers = 0;          // who saw it at the last look
        bool registered = false;  // LevelDebugSynchronizers.registerEntity: it is polled
        bool goals_told = false;  // lastSyncedValue is there
        bool brain_told = false;
        bool own_told = false;
        u64 own = 0;  // what its class registers by itself (ClassHooks::debug), as last told: a hash
    };
    // The subscriptions a mob's class registers by itself.
    static constexpr u32 kOwnDebug = 1u << proto::gen::debug_subscription::kBreezes | 1u << proto::gen::debug_subscription::kBees;
    std::vector<MindDebug> mind_debug_;  // by slot, while somebody is subscribed
    u32 debug_enabled_ = 0;              // ServerDebugSubscribers.enabledSubscriptions: a bit a subscription
    bool debug_asked_ = false;           // a player has asked for something (an operator or not: counted every loop)
    bool debug_awake_ = false;           // LevelDebugSynchronizers.sleeping, negated
    std::vector<ai::Mind*> mind_of_slot_;
    std::vector<ai::Mind*> minds_;  // every mind, in no order that is kept (what an operator is told walks it)
    std::vector<u8*> mind_blocks_;  // where minds are: blocks that never move (base::aligned_new)
    usize mind_block_used_ = 0;
    std::vector<std::vector<ai::Mind*>> mind_free_;  // by mob type: the places of minds that are gone
    std::vector<u32> walkers_;                       // the slots of the minds that follow a path: a block that changes asks them
    std::vector<u32> walker_scratch_;
    base::ByteBuf debug_scratch_;
    ai::PathScratch path_scratch_;
    ai::PathPool path_pool_;
    struct NearCell {
        i32 cx = INT32_MIN, cz = 0;
        u64 made = 0;  // which beginning of the lists it is of: near_made_
        u32 first = 0;
        u16 count = 0;
        bool within8 = false, awake = false;
    };
    static constexpr u32 kNearCells = 1024;
    std::vector<NearCell> near_cells_;
    std::vector<u32> near_players_;
    u64 near_tick_ = ~0ull;      // the tick the lists are of (~0: they are void)
    u64 near_made_ = 0;          // ...and how often they were begun anew
    bool near_anybody_ = false;  // ...and whether there is a player at all that is no spectator

    // ---- who has a UUID, and who somebody keeps in mind (entity/identity.hpp)
    // Of a row: itself while it is in the level - a player whose death is over is not, until it comes back.
    u32 in_level(u32 row) const { return row != kNone && (ents_.flags[row] & entity::flag::kGone) ? kNone : row; }
    // ServerLevel.getEntity(UUID): its row, kNone where nobody in this level has it. (Who is in another dimension is nobody
    // here: docs/conventions/dimensions.md, "Ids and handles".)
    u32 entity_with(const Uuid& id) { return in_level(ents_.find(id)); }
    // EntityReference.getEntity: who that is, if it is here - as it was found the last time, or by its UUID, once that one
    // is gone or where it never was found: its chunk may have come since, or the player be back. `though_gone`: a player who
    // is out of the level for now as well (flag::kGone).
    u32 referred(entity::Ref& who, bool though_gone = false) {
        if (!who.some) return kNone;
        u32 row = ents_.resolve(who.at);
        if (row == kNone && (row = ents_.find(who.id)) != kNone) who.at = ents_.handle(row);
        return though_gone ? row : in_level(row);
    }
    bool in_search(u32 row, const world::Aabb& box) const {
        return server::in_search(ents_.x[row], ents_.y[row], ents_.z[row], box);
    }
    entity::Ref refer_to(u32 row) const { return {ents_.uuid[row], ents_.handle(row), true}; }  // EntityReference.of(entity)

    // ---- what is kept of what a player did (docs/conventions/records.md). Whoever counts or tells something of a player says it
    // through these and through Game::Criteria (server/records/criteria.hpp), and in no other way.
    // ServerPlayer.awardStat, resetStat: the statistic, and every objective of the scoreboard that counts it
    // (server/records/stats.cpp).
    // (Where statistics are switched off there is one that is counted, which the phantoms ask: tick_stats, reset_stat.)
    void award_stat(u32 pi, stat::Id id, i32 n = 1) {
        if (LIKELY(has_.statistics)) count_stat(pi, id, n);
    }
    void award_stat(u32 pi, stat::gen::Custom which, i32 n = 1) { award_stat(pi, stat::custom(which), n); }
    void count_stat(u32 pi, stat::Id id, i32 n);
    void reset_stat(u32 pi, stat::Id id);
    void reset_stat(u32 pi, stat::gen::Custom which) { reset_stat(pi, stat::custom(which)); }
    void send_stats(u32 pi);  // ServerStatsCounter.sendStats: what changed since it asked last
    void tick_stats(u32 pi);  // ServerPlayer.doTick: what a tick of it counts
    void rode_so_far(u32 pi, u32 vehicle, double dx, double dy, double dz);  // ServerPlayer.checkRidingStatistics
    // PlayerAdvancements (server/records/advancements.cpp): of who has just joined, before anything is told; award, revoke
    // (false: nothing changed); flushDirty.
    void begin_advancements(u32 pi);
    void send_no_advancements(u32 pi);  // (...where they are switched off: an empty screen)
    bool award_criterion(u32 pi, u32 criterion);
    bool revoke_criterion(u32 pi, u32 criterion);
    void flush_advancements(u32 pi, bool show);
    // ...and what is around them: whom there is something to tell of (advancements_changed_), told once a tick; what an
    // advancement gives and who hears of it; its client's screen turns to another tree.
    void note_advancements(u32 pi);
    void tell_advancements();
    void reward_advancement(u32 pi, u32 advancement);
    void announce_advancement(u32 pi, u32 advancement);
    void award_recipes_of(u32 pi, std::span<const std::string> ids);
    // What a data pack's advancement gives besides points and recipes - loot, a function - may do anything: move rows, kill who
    // was just awarded. So it is owed, by whoever awards in the middle of something, and given where a command may run: behind a
    // packet, behind the players' ticks, behind the command it happened in (docs/conventions/records.md, "Of data packs").
    std::vector<RewardOwed> rewards_owed_;
    usize rewards_first_ = 0;  // what stands ahead of this one is being given by somebody further out
    bool owes_rewards() const { return UNLIKELY(rewards_owed_.size() > rewards_first_); }
    void give_owed_rewards();
    void give_reward(u32 pi, u32 advancement);
    // What one brings on by what it gives is given within it, as in vanilla, where each is a call inside the other: so many deep
    // at the most, and what is deeper comes behind. All that comes of one, outside of a run, may take as many commands as one
    // run may (max_command_sequence_length), a reward counting for one and a table for kTableCosts: what is left then waits for
    // the next tick, where all that has waited has as much between it. In a run the run's own end is theirs.
    static constexpr u32 kDeepestReward = 32;
    static constexpr i64 kTableCosts = 256;
    static constexpr usize kMostLateRewards = 1u << 16;
    std::vector<RewardOwed> rewards_late_;
    i64 rewards_left_ = 0;         // of those commands
    u32 rewards_depth_ = 0;        // give_owed_rewards in give_owed_rewards
    u32 recipes_depth_ = 0;        // reward_advancement in award_recipes in reward_advancement
    bool rewards_follow_ = false;  // what is awarded now is given as soon as that is done: it need not be announced ahead
    bool rewards_waited_ = false;  // those that are given now have waited: they have one end for all of them
    u64 late_said_ms_ = 0;         // when the log may say so again
    void give_late_rewards();
    void put_off_reward(const RewardOwed& owed);
    void take_late_rewards(u32 pi, std::vector<RewardOwed>& out);  // who goes to another dimension has them along
    void bring_late_rewards(u32 pi, std::span<const RewardOwed> brought);
    // The packs' library is another, and with it what advancements there are: every player's are counted in the new ones'
    // numbers. `was`: the tables that hold no more.
    void renumber_advancements(const advancement::Tables& was);
    bool enters_any_block_ = false;  // Criteria::enters_any_block, of those there are
    bool unanswered_said_ = false;   // the log has said that these ask too much of one event (Criteria::World::met_by)
    void on_seen_advancements(u32 pi, const proto::sb::SeenAdvancements& seen);
    std::vector<entity::Handle> advancements_changed_;  // whose Advancements::noted is set
    AdvancementFrame advancement_frame_;                // what several are told of theirs, made once
    // How many were awarded in this loop, and when: one reading of the clock for all of them, so that whoever is awarded the same
    // is told the same bytes.
    u32 awards_ = 0;
    i64 awards_ms_ = 0;
    // ServerPlayer.awardRecipes, resetRecipes: how many of them were new, were known (server/records/recipe_book.cpp).
    i32 award_recipes(u32 pi, std::span<const RecipeNumber> recipes);
    i32 reset_recipes(u32 pi, std::span<const RecipeNumber> recipes);
    void tell_learnt(u32 pi, std::span<const RecipeNumber> learnt);
    void send_recipe_book(u32 pi);  // ServerRecipeBook.sendInitialRecipeBook
    BookFrames book_frames_;        // what several players are told of their books, made once
    // The library has other recipes than `was`: whatever this game has of their numbers - its players' books, what made the
    // result that lies in a menu - goes along, and what is told of them is made anew. ...and of one who comes from a game that
    // had them.
    void follow_recipes(const std::shared_ptr<const item::Recipes>& was);
    void follow_recipes(Player& p);
    void frame_recipes();  // recipes_frame_
    // Whatever makes something by a recipe asks may_make before and says recipe_used behind (RecipeCraftingHolder); a menu does
    // by way of its MenuWorld, and of Effect::kRecipeUsed.
    bool may_make(u32 pi, RecipeNumber recipe) const;
    static bool menu_may_make(void* game, u32 pi, RecipeNumber recipe);
    void recipe_used(u32 pi, RecipeNumber recipe, std::span<const ItemStack> items);
    void furnace_taken(u32 pi);
    void on_place_recipe(u32 pi, const proto::sb::PlaceRecipe& c);
    void on_recipe_seen(u32 pi, const proto::sb::RecipeBookSeenRecipe& c);
    void on_recipe_book_settings(u32 pi, const proto::sb::RecipeBookChangeSettings& c);
    Used use_knowledge_book(u32 pi, const ItemStack& held, u32 hand);
    bool limited_crafting_ = false;  // the game rule: only what a player knows can it craft (GameRules.LIMITED_CRAFTING)
    // The scoreboard (server/records/scoreboard_game.cpp), for whatever of this game reads or writes it: what this loop has
    // counted until now is in it. Nothing here reaches it by `shared_`.
    Scoreboard& scoreboard() {
        if (UNLIKELY(!counted_.empty())) write_counted();
        return shared_.scoreboard();
    }
    // All of it to who has just joined (PlayerList.updateEntireScoreboard); what of it changed since, in any dimension, to every
    // player of this game - as a loop ends, and behind a command that changed it.
    void send_scoreboard(u32 pi);
    void tell_scoreboard();
    // Scoreboard.forAllObjectives(criterion, player, add(n) | set(n)): nothing, and next to no time, where no objective has it.
    // Else it is noted down, and written with all the rest of the loop, in this order, under one hold of the store: some
    // statistics of every player go up in every tick. (Of whoever the row is: a mob has a score too, by its UUID.)
    void score_add(u32 row, criterion::Id of, i32 n) {
        if (UNLIKELY(shared_.scoreboard().wants(of))) count_score(row, of, n, false);
    }
    void score_set(u32 row, criterion::Id of, i32 n) {
        if (UNLIKELY(shared_.scoreboard().wants(of))) count_score(row, of, n, true);
    }
    void count_score(u32 row, criterion::Id of, i32 n, bool sets);
    void note_score(std::string_view holder, std::span<const u8> called, criterion::Id of, i32 n, bool sets);
    void write_counted();
    // One of them: whose it is by the name its scores are kept by, which outlives its row - it may be gone or in another
    // dimension before the loop ends.
    struct Counted {
        criterion::Id of;
        i32 n;
        u32 at;            // in counted_names_: the name, and behind it what its holder is called (if a score shows that)
        u32 name, called;  // how long each is
        bool sets;
    };
    std::vector<Counted> counted_;
    base::ByteBuf counted_names_;
    bool counted_uuids_ = false;  // one of them is of somebody who is no player
    u64 scores_told_ = 0;         // how far into the scoreboard's log this game's players have been told
    ScoreboardSeen scores_seen_;  // ...and what they have of it by then

    // ---- teams (server/records/teams.cpp; docs/conventions/records.md, "Teams"): whose team somebody is of, asked by row -
    // where there is no team at all, at the cost of one test. Whoever has written of the teams calls follow_teams, and what it
    // reads from there on is what it wrote.
    void follow_teams();  // what is new of the teams is taken in: once a loop, behind a write, ahead of what is said to a team
    void teams_wake(bool tame_alone);  // who rests is asked again whom its team lets it push: whoever is of one, or who is tame
    // Entity.getTeam - TamableAnimal's: its own, or else its owner's -, as a number of teams_.view->teams; 0: it is of none.
    u32 team_of(u32 row) const { return LIKELY(ents_.teams.none()) ? 0 : team_among(row); }
    bool same_team(u32 row, u32 other) const {  // "isAlliedTo(other.getTeam())"
        if (LIKELY(ents_.teams.none())) return false;
        const u32 team = team_among(row);
        return team != 0 && team == team_among(other);
    }
    const Team* team_at(u32 number) const { return number == 0 ? nullptr : &teams_.view->teams[number]; }
    // "getTeam() == null ? "" : getTeam().getName()"
    std::string_view team_name(u32 number) const { return number == 0 ? std::string_view() : teams_.view->teams[number].name; }
    u32 team_of_player(const std::string& name) const {  // (wherever it is)
        return LIKELY(ents_.teams.none()) ? 0 : team_by_name(name);
    }
    u32 team_by_name(const std::string& name) const;
    // "!doTeamsAllowDamage(other)": the two are of one team, which does not let its own be hurt.
    bool teams_spare(u32 row, u32 other) const { return UNLIKELY(teams_spare_) && spared_by_team(row, other); }
    // ServerPlayer.canHarmPlayer: the game rule pvp, and their teams.
    bool can_harm_player(u32 row, u32 other) const { return LIKELY(pvp_) && !teams_spare(row, other); }
    u32 team_among(u32 row) const;
    bool spared_by_team(u32 row, u32 other) const;
    // What EntitySelector.pushableBy asks of the teams of the two, and nothing else: asked where some team has a rule
    // (teams_hold_).
    bool pushes_by_team(u32 row, u32 other) const;

    // ---- health and damage (server/entities/damage.cpp). Whatever takes health off anything takes it
    // through hurt(): what follows from a hit - who is told, what flinches, what dies - follows there.
    using DamageSource = entity::DamageSource;
    bool living(u32 row) const { return (ents_.flags[row] & entity::flag::kLiving) != 0; }
    float health(u32 row) const { return ents_.health(row); }
    // LivingEntity.isDeadOrDying / Entity.isAlive: what does not live is alive while it is there.
    bool dead_or_dying(u32 row) const;
    bool alive(u32 row) const { return !living(row) || health(row) > 0.0f; }
    entity::Vitals& vitals_of(u32 row);
    void keep_untickable(u32 slot);
    bool hurt(u32 row, const DamageSource& source, float damage);
    bool hurt_living(u32 row, const DamageSource& source, float damage);
    void tell_of_hit(u32 slot, const DamageSource& source, float original, float damage, const std::optional<float>& kept);
    u32 player_behind_hit(const DamageSource& source) const;
    bool hurt_item(u32 row, const DamageSource& source, float damage);
    bool hurt_armor_stand(u32 row, const DamageSource& source, float damage);
    i32 safe_for(u32 row) const;
    void keep_safe(u32 row, i32 ticks);
    bool invulnerable_to_base(u32 row, const DamageSource& source) const;
    bool invulnerable_to(u32 row, const DamageSource& source);  // ...LivingEntity's, with its class's own
    bool scales_with_difficulty(const DamageSource& source) const;
    // "!getGameRules().get(MOB_GRIEFING) && who instanceof Mob": of who is behind a hit (DamageSource.getEntity), or by its row.
    bool spared_by_rule(const DamageSource& source) const;
    bool spared_by_rule(u32 row) const;
    bool spared_by_rules(const DamageSource& source) const;  // Player.isInvulnerableTo: drowning_damage and its like
    void actually_hurt(u32 row, const DamageSource& source, float damage);
    bool immune_to(u32 row, const DamageSource& source);
    std::optional<float> apply_item_blocking(u32 row, const DamageSource& source, float damage);
    bool throws_back_at_nought(const DamageSource& source) const;
    void hurt_equipment(u32 row, const DamageSource& source, float damage, u32 first, u32 last);
    float after_armor(u32 row, const DamageSource& source, float damage);
    float disables_blocking(u32 row) const;
    float after_magic(u32 row, const DamageSource& source, float damage);
    void heal(u32 row, float amount);
    void cause_exhaustion(u32 pi, float amount);
    bool on_cooldown(const Player& p, const ItemStack& stack) const;
    void add_cooldown(u32 pi, const ItemStack& stack, i32 ticks);
    // Player.blockActionRestricted, mayUseItemAt: who may not build does so all the same where his stack names the block.
    bool action_restricted(u32 pi, proto::BlockPos pos);
    bool may_use_at(u32 pi, proto::BlockPos at, u32 face, const ItemStack& held);
    void end_cooldown(u32 pi, usize at);
    // Consumable.startConsuming, by who may eat it: begun on - or, of what takes no time, had: which is paid for as so many times
    // the bytes of its components, for there is no end to how often it is done in a tick. (And what takes a twentieth of a second
    // is had with every tick, by whoever does not lose it.)
    static constexpr u64 kHadAtOnce = 16;
    Used use_consumable(u32 pi, const ItemStack& held, u32 hand);
    void consume_it(u32 pi, const item::Edible& e, const ItemStack& used, u32 hand);  // Consumable.onConsume
    void after_use(u32 pi, const ItemStack& before, u32 hand);  // ItemStack.applyAfterUseComponentSideEffects
    void start_using(u32 pi, u32 hand, i32 ticks);
    void stop_using(u32 pi, bool spent = false);                     // spent: it was the last of its stack that it used
    void stop_used_before(u32 pi, const Player::Use& used);          // ...in the level it left (server/travel.cpp)
    void use_vibration(u32 row, const ItemStack& stack, u32 event);  // ItemStack.causeUseVibration
    void user_sound(u32 row, const item::Sound& sound, float volume, float pitch);  // Entity.playSound, of who uses something
    void use_sound(u32 row, const item::Edible& e, const ItemStack& stack);         // Consumable.emitParticlesAndSounds
    void ate_sound(u32 row, const item::Edible& e);                                 // FoodProperties.onConsume's
    void tick_use(u32 pi);
    void tick_cooldowns(u32 pi);
    void complete_using(u32 pi);
    void teleport_randomly(u32 pi, float diameter, bool trail);
    // ItemStack.finishUsingItem(level, this), of what a mob has in a slot: eaten or drunk, and what is left of it in its place.
    void mob_consumes(u32 slot, u32 equip_slot);
    void mob_consumed(u32 slot, const ItemStack& used);  // Consumable.onConsume, of a mob
    bool mob_teleports_randomly(u32 slot, float diameter, bool trail);
    bool lands_at(double& x, double& y, double& z, float width, float height);
    void teleport_trail(u32 type, proto::BlockPos origin, proto::BlockPos target);
    void moved_so_far(u32 pi, double dx, double dy, double dz, bool on_ground, bool sprinting);
    void tick_food(u32 pi);
    void set_difficulty(Difficulty difficulty);
    void kill(u32 row);
    void kill_entity(u32 row, u32 by);
    void ignite(u32 row, float seconds);
    void die(u32 row, const DamageSource& source);
    void create_wither_rose(u32 row, u32 killer);  // (server/mobs/mob_wither.cpp)
    void drop_death_loot(u32 row, const DamageSource& source);
    u32 drop_from_loot_table(u32 row, const DamageSource& source, bool player_killed, u32 table);
    u32 drop_from_table_of(u32 row, const DamageSource& source, bool player_killed, const LootTable& table);
    bool killed_entity(u32 row, const DamageSource& source);  // Entity.killedEntity; false: it is something else now
    void player_dies(u32 pi, const DamageSource& source);
    void tell_owner_died(u32 pi);  // ...the other games, for the pearls it has there
    void player_gone(u32 pi);
    bool end_death(u32& row);
    bool death_over(u32 pi) const;
    bool tick_vitals(u32 row);
    void tick_untickable_vitals();
    void count_vitals_apart(u32 row);
    bool tick_base_health(u32 row, u8 hurts, bool burned, double eye_y);
    bool tick_health(u32 row, phys::Body& body, Burnt burnt, double eye_y, bool carefully, bool based = false);
    void breathe(u32 row, bool eyes_in_water, double eye_y);
    bool breathes_water(u32 row) const;  // LivingEntity.canBreatheUnderwater
    bool gasp(u32 row, i32 before, bool dry);
    void raise_dust(u32 row, world::BlockState on, proto::BlockPos at, double fell);
    void fall_on(u32 row, world::BlockState state, proto::BlockPos at, double distance, bool carefully);
    bool cause_fall_damage(u32 row, double distance, float modifier, u32 type);
    void play_block_fall_sound(u32 row, u32 but);
    // LivingEntity.knockback(power, xd, zd, source, damage, comesFromEffect): what it is thrown for, which a class of its own
    // asks (ClassHooks::knockback).
    struct Thrown {
        const DamageSource* source = nullptr;
        float damage = 0.0f;
        bool from_effect = false;
    };
    void knockback(u32 row, double power, double xd, double zd, const Thrown& by);
    std::array<double, 2> default_knockback(u32 row, const DamageSource& source, float damage);
    void mark_hurt(u32 row);
    void entity_event(u32 row, u8 event);
    void make_sound(u32 row, u32 sound, float louder = 1.0f, float higher = 1.0f);
    u32 hurt_sound(u32 row, const DamageSource& source, bool death) const;
    // CombatTracker. A player's is its own (Player::combat); that of what may be somebody's (entity::is_tamable) and of what has
    // a name of its own is a Fight, for its owner, and the log, are told what it died of; nobody reads any other's. (From when it
    // has its name: vanilla's has the hits of before too, and may say that one that was named as it fell was doomed to.)
    struct Fight {
        std::vector<Player::CombatEntry> hits;
        i32 last_damage_tick = 0;  // in its own ticks
        bool in_combat = false;
    };
    entity::BySlot<Fight> fights_;
    Player::CombatEntry combat_entry(u32 row, const DamageSource& source, float damage) const;
    void record_damage(u32 pi, const DamageSource& source, float damage);
    void record_fight(u32 row, const DamageSource& source, float damage);
    void recheck_combat(u32 pi);
    text::Text death_message(u32 row);
    text::Text attack_message(u32 row, const Player::CombatEntry& hit);
    bool holds_named(u32 who, item::ItemStack& held) const;
    std::string log_name(u32 row) const;
    void hurt_by_player(u32 row, const DamageSource& source);  // LivingEntity.resolvePlayerResponsibleForDamage
    void tick_player_health(u32 pi);
    void tick_player_body(u32 pi);
    // (mob effects, of what only server/entities/effects.cpp calls)
    void effect_modifiers(u32 row, u32 effect, i32 amplifier);
    // (`source`: the row of who gave it, for the trigger effects_changed; kNone: "source == null".)
    void on_effect_added(u32 row, const entity::Effect& e, u32 source);
    void on_effect_updated(u32 row, const entity::Effect& e, bool refresh, u32 source);
    void on_effect_removed(u32 row, const entity::Effect& e);
    void effect_to_riders(u32 row, const entity::Effect& e, bool gone);
    void effect_moves(u32 row, u32 effect);
    bool apply_effect_tick(u32& row, const entity::Effect& e);
    void on_mob_removed(u32 row, const entity::Effect& e);

    // ---- a hit by hand (server/entities/combat.cpp)
    void on_attack(u32 pi, const proto::sb::Attack& a);
    void on_interact(u32 pi, const proto::sb::Interact& i);
    world::Aabb box_of(u32 row) const;
    // ...of one whose size was asked already (size_of): what needs its box and its eyes asks once.
    world::Aabb box_of(u32 row, const PoseSize& size) const {
        if (UNLIKELY(ents_.type[row] == proto::gen::entity_type::kShulker)) return shulker_box(row);
        return world::entity_box(ents_.x[row], ents_.y[row], ents_.z[row], size.width, size.height);
    }
    double eye_y(u32 pi) const;
    float attack_strength(u32 pi, float a) const;
    bool cannot_attack_with(u32 pi, const ItemStack& stack, i32 tolerance) const;
    bool within_attack_range(u32 pi, const ItemStack& weapon, const world::Aabb& box, double buffer) const;
    DamageSource attack_source(u32 pi, const ItemStack& weapon) const;
    bool can_crit(u32 pi, u32 row) const;
    void attack(u32 pi, u32 row, u32 part = kNone);
    void extra_knockback(u32 pi, u32 row, float amount, const double old[3], const Thrown& by);
    void damage_stats_and_hearts(u32 pi, entity::Handle target, u32 type, float old_health, const double (&middle)[3]);
    void gather_near(const world::Aabb& area);
    void living_in(const world::Aabb& box, std::vector<entity::Handle>& found);
    // Level.getEntitiesOfClass, of what lives, moves or stands in a grid: `fn(row)` for whoever touches `area` - players that
    // watch or are dead among them -, in the order of the grids' cells, where vanilla has that of its entity sections. `fn` makes
    // and removes nobody.
    template <class Fn>
    void each_near(const world::Aabb& area, Fn&& fn) const {
        const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
        const i32 x0 = push_cell_of(area.min[0] - reach), z0 = push_cell_of(area.min[2] - reach);
        const i32 x1 = push_cell_of(area.max[0] + reach), z1 = push_cell_of(area.max[2] + reach);
        const auto look = [&](u32 slot) {
            const u32 row = ents_.by_slot(slot);
            if (row != kNone && world::intersects(area, box_of(row)) && in_search(row, area)) fn(row);
        };
        push_grid_.for_each(x0, z0, x1, z1, look);
        still_grid_.for_each(x0, z0, x1, z1, look);
    }
    // Level.getEntitiesOfClass(ServerPlayer.class, area), which a trigger is said to: `fn(pi)`, of who watches not
    // (NO_SPECTATORS), nor of who is out of the level. Through the players and not the grids: a crafter asks with everything it
    // throws out, and may stand among a farm's mobs. Where they are - three columns - is asked first, a Player of who is about.
    template <class Fn>
    void players_in(const world::Aabb& area, Fn&& fn) const {
        for (u32 pi = 0; pi < players_.size(); ++pi)
            if (UNLIKELY(in_search(pi, area)) && !(ents_.flags[pi] & entity::flag::kGone) && !players_[pi].spectator() &&
                world::intersects(area, box_of(pi)))
                fn(pi);
    }
    void sweep_attack(u32 pi, entity::Handle target, const world::Aabb& target_box, float base, const DamageSource& source,
                      float scale);
    void attack_effects(u32 pi, i32 target_id, bool crit, bool sweep, bool full, bool stab, float magic);
    void item_attack_interaction(u32 pi, entity::Handle target, bool target_lives, const DamageSource& source, bool apply,
                                 u32 slot = item::equip::kMainhand, u32 part = kNone);
    void spin_interaction(u32 pi, entity::Handle target, bool target_lives, const DamageSource& source, u32 part);
    u32 weapon_place(u32 pi) const;  // where weapon_item is, as Enchants has it
    // `at`: where the weapon is, an EquipmentSlot of whoever hit or one of Enchants' own; `part`: which part of a dragon was hit.
    void post_attack_effects(entity::Handle victim, const DamageSource& source, const ItemStack* weapon,
                             u32 at = item::equip::kMainhand, u32 part = kNone);
    // (`item`: what an ITEM particle is a crumb of - ItemParticleOption. `block`: the state a BLOCK particle is a chip of -
    // BlockParticleOption.)
    // (How many were told.)
    u32 send_particles(u32 particle, double x, double y, double z, i32 count, double dx, double dy, double dz, double speed,
                       u32 item = 0, u32 block = proto::cb::LevelParticles::kNoBlock,
                       const proto::cb::LevelParticles::Vibration* vibration = nullptr);
    u32 send_particles(const proto::cb::LevelParticles& particles);  // ...of any option and any RandomizationType
    // One TRAIL particle that begins at a place, to whoever is within 512 blocks of it.
    void send_trail(double x, double y, double z, const proto::cb::LevelParticles::Trail& trail);
    void animate(u32 pi, i32 target_id, u8 action);
    void look_of(u32 pi, float yaw, double view[3]) const;
    struct Touched {  // an entity, or the part of a dragon that `part` says
        entity::Handle who;
        u32 part = kNone;
    };
    void entities_along(u32 row, const ItemStack& weapon, std::vector<Touched>& hit);
    bool stab_attack(u32 pi, u32 slot, Touched target, float base, bool deals_damage, bool deals_knockback, bool dismounts);
    void piercing_attack(u32 pi);
    void kinetic_tick(u32 row, const ItemStack& stack, u32 hand, i32 used);
    void post_piercing_attack(u32 row);
    static constexpr double kMostThrown = 100.0;  // blocks a tick
    void throw_as_it_looks(u32 row, const double (&direction)[3], const double (&scale)[3], float magnitude);
    bool can_smash(u32 row) const;
    float mace_bonus(u32 row, const ItemStack& weapon, const item::Hit& who, u32 victim, const DamageSource& source);
    void mace_hurt_enemy(u32 holder, entity::Handle target);
    // LivingEntity.setIgnoreFallDamageFromCurrentImpulse(true, position), which is applyPostImpulseGraceTime(40) as well.
    void begin_impulse(u32 pi, double x, double y, double z) {
        Player& p = players_[pi];
        p.impulse = true, p.impulse_x = x, p.impulse_y = y, p.impulse_z = z;
        p.impulse_grace = std::max<u8>(p.impulse_grace, 40);
    }
    void reset_impulse(u32 pi) { players_[pi].impulse = false, players_[pi].impulse_grace = 0; }
    void try_reset_impulse(u32 pi) {
        if (players_[pi].impulse_grace == 0) players_[pi].impulse = false;
    }
    bool can_freeze(u32 row) const;
    static constexpr i32 kTicksToFreeze = 140;  // Entity.getTicksRequiredToFreeze
    void freeze_for_ticks(u32 row, i32 ticks);
    void tick_frost(u32 row, u32 freezes, bool in_powder_snow, bool ignited);
    void frost_speed(u32 row);
    phys::Kind player_kind(u32 pi) const;
    void on_client_command(u32 pi, const proto::sb::ClientCommand& c);
    void respawn(u32 pi);
    void restart_view(u32 pi, i32 cx, i32 cz);
    void drop_all(u32 pi);

    // ---- attributes (server/entities/attributes.cpp). An entity's are entity::Attributes' (ents_.attrs),
    // which anybody reads; whoever writes one writes it here, because more follows from a write
    // than the value: who is told, whose tick reads it, what rests on it.
    // What a tag, a command or a stack may put on one entity, in bytes of modifiers as a packet carries them.
    static constexpr u32 kMaxModifierBytes = entity::Attributes::kMostWeight;
    // `write(attributes, slot)` changes attribute `a` of the entity in `row`; then what follows.
    template <class F>
    void change_attribute(u32 row, u32 a, F&& write) {
        write(ents_.attrs, ents_.slot[row]);
        attribute_changed(row, a);
    }
    void attribute_changed(u32 row, u32 a);
    void equipment_changed(u32 row, const ItemStack* before, const ItemStack* now, bool set = true);
    void change_worn_modifiers(u32 row, const std::vector<item::Given>& gone, const std::vector<item::Given>& come);
    void attributes_loaded(u32 row);
    void take_kept_attributes(u32 slot, std::span<const u8> kept);  // (server/save/persist.cpp)
    // ---- what the enchantments of data packs do (server/entities/enchantment_effects.hpp): the components of
    // EnchantmentEffectComponents that are asked there and not of the jar's rows, a bit each - none, without a pack.
    u32 beside_ = 0;
    std::unique_ptr<Enchants> enchants_;
    bool beside(proto::gen::combat::Does which) const { return UNLIKELY((beside_ >> which & 1) != 0); }
    // ---- what enchanted boots do where their wearer goes (server/entities/boots.cpp)
    void boots_changed(u32 row, const ItemStack& now, bool changed);
    void stop_boots(u32 row);
    void quicken(u32 row, const proto::gen::combat::Quicken& q, u32 level);
    bool stands_on_ground(u32 row) const;
    bool on_quick_ground(u32 row);
    void tick_boots(u32 row);
    void run_boots(u32 row);
    // ReplaceDisk, of ice: under `row`, as far as `reach`, about the block that is `offset` from the one its feet are in.
    void lay_disk(u32 row, i32 reach, const signed char (&offset)[3], world::BlockState state, u32 event);
    bool freezes_over(proto::BlockPos pos) const;
    void walk_effects(u32 row);
    phys::AttributeValues physics_values(u32 slot) const;
    void refresh_attributes(u32 row);
    void refresh_pending_attributes();
    void finalize_spawn(u32 slot, SpawnGroup* group = nullptr, SpawnReason reason = SpawnReason::kOther);
    void finalize_shared(u32 slot, SpawnGroup& group, SpawnReason reason);
    void set_sprinting(u32 pi, bool on);
    void update_player_attributes(u32 pi);
    float max_health(u32 row) const;
    static float type_health(u32 type);
    void set_health(u32 row, float health);
    // An attribute this server does not act on, with the value it would get: refused, in `why`.
    static bool attribute_refused(u32 a, double value, bool player, std::string& why);
    // The attributes a tag gives an entity (AttributeInstance.Packed.LIST_CODEC), read.
    struct TagAttribute {
        u8 attribute;
        double base;
        std::vector<entity::Modifier> modifiers;
    };
    static void read_attributes_tag(nbt::Tag list, std::vector<TagAttribute>& out);
    void write_attributes_tag(u32 row, nbt::Writer& w) const;

    // ---- mob effects (server/entities/effects.cpp). An entity's are entity::Effects' (ents_.effects), which
    // anybody reads - ents_.effects.has(slot, fx::kX), amplifier(slot, fx::kX); whoever gives or
    // takes one does it here, because more follows than the list: its attributes, who is told,
    // what the entity's data shows.
    bool can_be_affected(u32 row, u32 effect) const;
    bool add_effect(u32 row, entity::Effect e, u32 source_slot = kNone);
    bool add_own_effect(u32 row, entity::Effect e);  // of a goal, to the mob it is of
    std::span<const u32> effect_on_players_around(u32 source, const double at[3], double radius, const entity::Effect& e,
                                                  i32 limit);
    void effect_started(u32 row, const entity::Effect& e);
    bool remove_effect(u32 row, u32 effect);
    bool remove_all_effects(u32 row);
    void effects_of_the_dead(u32 row, bool killed);
    void effects_come_along(u32 pi);
    // `direct`, `owner`: what gives it - a potion, a cloud, who drinks - and whose doing that is, as slots; kNone: nobody.
    void apply_instant_effect(u32 row, u32 effect, u32 amplifier, double scale, u32 direct, u32 owner);
    static bool can_be_affected_by(u32 type, u64 effects);
    // What potions that break and clouds give, to all they reach: so many effects a tick (counted as they are tried, had or not)
    // and no more, whoever threw what - a dispenser has nobody to charge. Asked before each of those who are
    // reached. An effect costs about a microsecond; two hundred people at once under ten potions of two effects each are at it.
    // Beyond it a splash reaches nobody else, and a cloud comes to them with its next fifth tick. (Vanilla gives them all,
    // however long it stands still.)
    static constexpr u32 kGivenPerTick = 4096;
    bool may_give() {
        if (given_at_ != time_) given_at_ = time_, given_ = 0;
        return LIKELY(given_ < kGivenPerTick);
    }
    u64 given_at_ = 0;
    u32 given_ = 0;
    bool tick_effects(u32 row);
    void queue_effects(u32 row);
    void tick_untickable_effects();
    void update_dirty_effects();
    void send_active_effects(u32 pi);
    // ServerPlayer's post effects (server/commands/posteffect.cpp): sendPostEffects; whoever's have changed is told once a tick;
    // whether anybody's have.
    void send_post_effects(u32 pi);
    void tell_post_effects();
    bool post_effects_changed_ = false;
    void set_absorption(u32 row, float absorption);
    void consume_effects(u32 row, item::ConsumeEffects effects);
    void drink_potion(u32 pi, const ItemStack& stack);
    bool death_protection(u32 row, const DamageSource& source);
    void on_mob_hurt(u32 row);
    void effects_dirty(u32 row);
    i32 tick_count(u32 row) const;  // Entity.tickCount of anything, whenever it is asked
    // ...and of one that moves by itself, in its own turn: what its tick asks every time.
    u64 tick_count_in_turn(u32 slot) const { return entity_tick_ - movers_[slot].born + 1; }
    static u32 find_effect(std::string_view name);
    static void read_effects_tag(nbt::Tag list, std::vector<entity::Active>& out);
    void load_effects(u32 row, std::vector<entity::Active>&& effects);
    void write_effects_tag(u32 row, nbt::Writer& w) const;

    // ---- the world's clocks (server/time.cpp)
    void tick_clocks(bool runs);
    void send_clocks(u32 pi);
    void clock_changed(u32 clock);
    proto::cb::SetTime::Clock clock_state(u32 clock) const;
    void save_time();
    // Level.updateSkyBrightness: of the overworld's clock and the weather, whenever either changed.
    void update_sky_brightness();

    // ---- the world border (server/world_border.cpp; the border itself is world_'s: world/border.hpp)
    void tick_border();
    void border_moved(const world::Border& was);
    float border_hurts(u32 pi) const;
    void send_border(u32 pi);
    // WorldBorder.isWithinBounds: of a block, and of a box
    bool in_border(proto::BlockPos pos) const { return world_.border().within_block(pos.x, pos.z); }
    bool box_in_border(const world::Aabb& box) const {
        return world_.border().within_box(box.min[0], box.min[2], box.max[0], box.max[2]);
    }
    // Level.mayInteract, of a player: "!server.isUnderSpawnProtection(this, pos, player) && getWorldBorder().isWithinBounds(pos)"
    // - of which there is the second.
    bool may_interact(proto::BlockPos pos) const { return in_border(pos); }
    bool out_of_hand(u32 row) const;
    proto::BlockPos block_of_target(u32 row, u32 part) const;

    // ---- the weather (server/weather.cpp)
    void tick_weather();
    void send_weather(u32 pi);
    void set_weather(i32 clear_time, i32 rain_time, bool raining, bool thundering);
    void reset_weather_cycle();
    void tell_weather();
    i32 draw_weather(WeatherSpan span) {
        return span.min + static_cast<i32>(random_int(static_cast<u32>(span.max - span.min + 1)));
    }
    bool raining() const { return is_raining(rain_level_); }                        // Level.isRaining
    bool thundering() const { return is_thundering(rain_level_, thunder_level_); }  // Level.isThundering
    u32 falls_in(proto::BlockPos pos) const;                                        // Level.precipitationAt, rain or snow
    bool raining_at(proto::BlockPos pos) const;                                     // Level.isRainingAt
    bool in_water_or_rain(u32 row) const;                                           // Entity.isInWaterOrRain
    // Entity.isInWater, of anybody that lives: as the tick of its body found it last - so a player who sits in a boat is in none
    // that stands lower than its rim (getFluidInteractionBox), whatever Player::in_water says, which goes by their box alone.
    // in_any_water: ...and of what no Mover's kind moves - a mannequin; a player too, who then is in water while they sit in a
    // boat: of a player ask in_water -, by its box where it stands.
    bool in_water(u32 row) const {
        const u32 slot = ents_.slot[row];
        return slot < movers_.size() && movers_[slot].body.in_water;
    }
    bool in_any_water(u32 row) const;
    void find_spawn();
    void find_spawn_in_files();
    void world_begins_here();
    proto::BlockPos world_begins() const;
    proto::BlockPos spawn_now() const;  // MinecraftServer.getRespawnData().pos(): within the world border
    void tend_world_spawn();            // MinecraftServer.updateEffectiveRespawnData (server/world_border.cpp)
    bool room_to_appear(proto::BlockPos at) const;
    bool find_spawn_place(SpawnSearch& search, proto::BlockPos about, double out[3]);
    bool spawn_chunk_ready(proto::BlockPos at);
    void set_world_spawn(proto::BlockPos pos, float yaw, float pitch);
    proto::cb::SetDefaultSpawnPosition spawn_position(proto::BlockPos at) const;
    proto::cb::SetDefaultSpawnPosition spawn_position() const { return spawn_position(spawn_now()); }
    void on_command_suggestion(u32 pi, const proto::sb::CommandSuggestion& c);
    void answer_suggestions();
    struct AskContext {  // who asks what a line could go on with
        Game* game;
        u32 player;
    };
    static void ask_server(void* who, const cmd::Registry::Asked& asked, std::vector<std::string>& out);
    // ---- how fast the game ticks (server/time.cpp): ServerTickRateManager, with who is told
    void set_tick_rate(float rate);
    void freeze(bool frozen);
    void set_frozen(bool frozen);
    bool step_game_if_paused(i32 ticks);
    bool stop_stepping();
    bool stop_sprinting(cmd::Invocation& by);
    bool request_game_to_sprint(i32 ticks);
    void finish_tick_sprint(cmd::Invocation* by);
    bool check_should_sprint_this_tick();

    // ---- chat (server/chat.cpp)
    void on_chat(u32 pi, const proto::sb::Chat& c);
    void on_chat_ack(u32 pi, u32 offset);
    bool may_show_key(u32 pi);
    bool on_chat_session(u32 pi, const proto::sb::ChatSessionUpdate& u);
    bool chat_seen(u32 pi, const proto::sb::LastSeenUpdate& update, chat::SeenIds& seen);
    bool enforces_secure_profile() const;
    // SignedMessageChain.Decoder.unpack of what this player's client says it said: `m` has its text and is given the rest. False,
    // and the player is told why: it said nothing.
    bool unpack_chat(u32 pi, const u8* signature, i64 sent_ms, i64 salt, const chat::SeenIds& seen, ChatMessage& m);
    void chat_refused(u32 pi, std::string_view key);  // handleMessageDecodeFailure
    // What of a line can be signed (SignableCommand): its message arguments, by their names.
    struct Signable {
        std::string_view name;
        std::string text;
    };
    std::vector<Signable> signable(std::string_view line, u8 level) const;
    bool sign_arguments(u32 pi, const proto::sb::ChatCommand& c, std::string_view line, const chat::SeenIds& seen,
                        cmd::Source& source);
    void send_chat_sessions(u32 pi);
    void say_chat_session(const Uuid& whose, std::span<const u8> told);  // ...to everybody here
    void tell_chat_session(u32 pi, const Uuid& whose, std::span<const u8> told);
    chat::Speaker speaker(const Uuid& who) const;
    bool begin_heard_chat(std::span<const u8> record, chat::Relay::Reach reach);
    void kick_unheard();
    bool detect_spam(u32 pi, bool chat);
    void encode_chat(const ChatMessage& m, u32 chat_type, const text::Text& name, const text::Text* target,
                     chat::Relay::Reach reach);
    void deliver_chat(u32 pi, bool system);
    void broadcast_chat(const ChatMessage& m, u32 chat_type, const text::Text& name);
    void send_chat(u32 pi, const ChatMessage& m, u32 chat_type, const text::Text& name, const text::Text* target);
    void mail_chat(const cmd::Named& to, const ChatMessage& m, u32 chat_type, const text::Text& name);
    void broadcast_system(const text::Text& message, u32 except = kNone);
    static text::Text chat_content(const ChatMessage& m);
    static text::Text decorate_chat(u32 chat_type, const text::Text& name, const text::Text* target, const text::Text& content);
    text::Text join_names(const std::vector<u32>& slots) const;

    // ---- commands (server/commands/commands.cpp)
    void init_commands();
    void on_chat_command(u32 pi, const proto::sb::ChatCommand& c);
    // `wanted`: somebody asks what it comes to, which is what this returns then - unless another command runs this one: it comes
    // behind that, and nothing is known of it yet (server/commands/run.cpp). `beside`: where who says it again and again keeps
    // what was read of it.
    Outcome run_command(const cmd::Source& source, std::string_view line, bool wanted = false, ReadLine* beside = nullptr);
    // The command at the end of a line, for who it is run by behind what stands in front: here and now, and a part of no run.
    Outcome do_command(const cmd::Source& source, std::string_view words, u8 level, bool forked = false);
    void unreadable(const cmd::Source& source, std::string_view words, const cmd::Error& why);
    void packs_changed();  // library_ is another
    // ServerFunctionManager.execute, of each: by their places in this game's library, as its tags have them - or by their
    // identifiers (server/commands/functions.cpp).
    void run_functions(std::span<const u32> functions, const cmd::Source& source);
    void run_functions(std::span<const std::string> ids, const cmd::Source& source);
    void run_console();

    // ---- what is done in several dimensions as one (server/floor.hpp)
    // The other games that this one needs stand still for as long as one of these is there: a command line is one, and so is
    // whatever else has more than one thing done elsewhere that nothing may come between. The last of them lets the floor go.
    struct InOneGo {
        explicit InOneGo(Game& g) : g_(g) { ++g_.in_one_go_; }
        ~InOneGo() {
            if (--g_.in_one_go_ != 0 || g_.floor_.listens()) return;  // (it is a part of another game's)
            g_.floor_.let_go();
            g_.gone_.clear();
        }
        InOneGo(const InOneGo&) = delete;
        InOneGo& operator=(const InOneGo&) = delete;

      private:
        Game& g_;
    };
    u32 in_one_go_ = 0;
    // `work(that game, what)`, over there and now: what it was to do is done when this returns. False, and nothing was done: that
    // dimension does not tick. `what` is the caller's: plain things and bytes, of which nothing is a row, a handle to be looked
    // up there, a stack or a pool's buffer (FloorEnd::Work). No mutex is held by who calls this, and what it had found out about
    // its own world is looked up again behind it: another game's command may have been done here while this one waited for the
    // floor.
    template <class T>
    bool have(u32 dimension, void (*work)(Game& there, T& what), T& what) {
        if (dimension == dimension_) return work(*this, what), true;
        struct Asked {
            void (*work)(Game&, T&);
            T* what;
            LootWork* pays;  // (what is asked over there is asked by the line that is run here, and paid by it: Run::Purse)
            std::vector<Begun> begun;
        } asked{work, &what, loot_work_, {}};
        const bool done = call_there(
            dimension,
            [](void* there, void* at) {
                Asked& a = *static_cast<Asked*>(at);
                const ForAnother doing(*static_cast<Game*>(there), a.pays, a.begun);
                a.work(*static_cast<Game*>(there), *a.what);
            },
            &asked);
        if (UNLIKELY(!asked.begun.empty())) begin_here(std::move(asked.begun));
        return done;
    }
    bool call_there(u32 dimension, FloorEnd::Work work, void* what);
    // The functions and lines that another game has begun while it did something for this one: a part of the run that is under
    // way here (Commands.executeCommandInContext), or, where none is, run now.
    void begin_here(std::vector<Begun>&& begun);
    // What this game does for another is nobody's here: not the player's whose packet it may stand in the middle of, and no part
    // of a run of its own, which may be waiting in the middle.
    struct ForAnother {
        ForAnother(Game& g, LootWork* pays, std::vector<Begun>& begun);
        ~ForAnother();
        Game& g_;
        const u32 acting_;
        const entity::Handle pays_;
        const void* const waited_;  // Tables::carrying_out
        LootWork* const work_;
        std::vector<Begun>* const begun_;  // Run::begun
    };

    // ---- a line, and what of it is another dimension's (server/commands/errands.cpp; server/commands/errand.hpp says how)
    // A line about who may come in (KeptLine::in_turn) that waits for Mojang to say whose a name is, or behind one that does:
    // they are run in the order they were typed, whoever typed them.
    struct Held {
        cmd::Source source;
        std::string line;
        u8 level = 0;      // what it is read with
        u64 question = 0;  // what was asked (Names::ask), and of whom; 0: nothing, it stands behind another
        std::string asked;
        // Who typed it, wherever that player is by now; nobody: the console, a command block.
        Uuid who{};
        Uuid address{};  // ...and from where it played: that may be banned by the time it has gone
        std::string name;
    };
    bool waits_its_turn(const KeptLine& line, const cmd::Source& source);
    // (`fault`: what is wrong with it is the caller's to say.)
    Outcome carry_out(const KeptLine& line, const cmd::Source& source, bool forked, bool wanted, Fault& fault);
    void act(const KeptLine& line, const std::vector<LineSelector>& selectors, DeedThere& deed);
    Outcome say_parts(const cmd::Source& source, std::vector<cmd::Part>& parts, Outcome came, bool forked, Fault& fault);
    u32 asks(const cmd::Selector& sel, const cmd::Source& now, bool players_only, bool listed);
    cmd::Named named(u32 row) const;
    void name_here(const cmd::Selector& sel, const cmd::Source& now, bool players_only, cmd::NamedList& out);
    void name_here(const LineSelector& s, const cmd::Source& now, cmd::NamedList& out);
    // (False: it is no line in one of them, which has read other packs.)
    bool name_everywhere(const LineThere& at, const std::vector<LineSelector>& selectors, u32 ask,
                         std::vector<cmd::NamedList>& named);
    bool line_stacks(cmd::Invocation& in, std::vector<u8>& out);  // (server/commands/commands.cpp)
    cmd::Invocation invocation(const KeptLine& line, const std::vector<LineSelector>& selectors, const DeedThere& deed);
    void name_listed(const cmd::Selector& sel, const cmd::Source& now, cmd::NamedList& list);
    // ...each of them: `fn(seat, row)`, for a selector that asks nothing a row of the roster does not say.
    void each_listed(const cmd::Selector& sel, const cmd::Source& now, const std::function<void(u32, const Roster::Row&)>& fn);
    void choose(const cmd::Selector& sel, const cmd::Source& now, bool players_only, cmd::NamedList& list);
    // ...and what another game has this one do of it.
    static void find_there(Game& g, NamesThere& ask);
    static void stacks_there(Game& g, StacksThere& ask);
    static void do_there(Game& g, DeedThere& deed);
    static void say_there(Game& g, Said& said);
    // What a source is told that is in another dimension. While a command runs it is put here, and said behind the command: a
    // handler waits for nobody. Null: no command runs, and it is owed (say_owed) until the loop comes to where commands are run.
    std::vector<Said>* saying_ = nullptr;
    std::vector<Said> owed_words_;
    struct Saying;
    void tell_elsewhere(Said&& said);
    void say_all(std::vector<Said>& said);
    void say_owed();
    // The lines that wait for Mojang.
    std::vector<Held> held_;
    void run_held();
    // The server stops: the lines about who may come in that wait are done as far as they can be without anybody else's answer,
    // and the log has the rest.
    void run_last_lines();
    void say_too_late();  // ...and what comes when that has been: a line is not done, and an answer is said
    void not_done(const cmd::Source& source, std::string_view line);
    std::shared_ptr<void> assorted_;  // Assorted::Waits; null: no line waits for chunks or a profile
    // Null: nothing is recorded, or nothing that this game has a part in. (By a shared_ptr, which wants to know what it is where
    // one is made, and nowhere else.)
    std::shared_ptr<ProfilingState> profiling_;
    u32 profiling_word_ = 0;  // Recorder::word, as it was last looked at
    u32 profiling_out_ = 0;   // archives that a worker is writing
    // ---- who runs a line, and who is told (cmd::Source)
    cmd::Source source_of(u32 pi) const;
    cmd::Source console_source() const;
    cmd::Source console_source(const cmd::ConsoleLine& line) const;
    // CommandSourceStack.getEntity and getPlayer, as rows; kNone: it is nobody (or, of the second, no player) - or it is
    // `elsewhere`, or has gone since.
    u32 entity_of(const cmd::Source& source) const;
    u32 player_of(const cmd::Source& source) const;
    bool elsewhere(const cmd::Source& source) const;
    proto::BlockPos block_pos_of(const cmd::Source& source, const cmd::Coordinates& c);
    u32 told_row(const cmd::Source& source);
    u32 told_in(const cmd::Source& source);
    // getTextName, getDisplayName, and Entity.getEyeHeight of its entity - wherever that is, or was when the command took it
    // away.
    std::string text_name(const cmd::Source& source);
    text::Text shown_name(const cmd::Source& source);
    float eyes_of(const cmd::Source& source);
    struct Called {
        std::string plain;
        text::Text shown;
        float eyes = 0;
    };
    struct CalledThere {
        const cmd::Source* source = nullptr;
        Called called;
    };
    Called called(const cmd::Source& source);
    // PlayerList.getPlayerByName: has nobody who is online, here or in another dimension, that name, whatever its case? What a
    // pack keeps numbers under is such a name as a rule ("$timer"), and is asked about with every line that has it. False:
    // somebody may.
    bool nobody_called(std::string_view name);
    std::vector<u32> called_online_;    // of all who are online, a hash of each one's name in small letters; 0: free
    u64 called_as_of_[2] = {~0ull, 0};  // people_changes_ and the roster's, when that was made
    u64 people_changes_ = 0;            // another whenever players_ has others in it
    static void called_there(Game& g, CalledThere& ask);
    static void block_called_there(Game& g, CalledThere& ask);
    entity::Handle running_as_ = 0;  // the entity a command is being run by; 0: none, or by nobody
    // Who was taken away while a run is under way, for as long as that is (server/commands/gone.hpp): some source of it may be
    // that one still.
    GoneList gone_;
    void remember(u32 row);
    Called called(const Gone& gone) const;
    cmd::Named named(const Gone& gone) const;
    const Gone* gone_self(const cmd::Selector& sel, const cmd::Source& source, bool players_only = false) const;
    // What a type is called by beside its name: an item entity by its item, a falling block by its block, a villager by its
    // trade.
    u32 kind_of(u32 row) const;
    static text::Text name_as(u32 type, u32 kind, std::span<const u8> custom_name);
    void send_commands(u32 pi);
    void send_permission_level(u32 pi);
    void system_message(u32 pi, const text::Text& message, bool overlay = false);
    bool command_heard(const cmd::Source& source, bool broadcast) const;  // is somebody told, if it is said?
    void command_success(const cmd::Source& source, const text::Text& message, bool broadcast);
    void command_failure(const cmd::Source& source, const text::Text& message);
    void command_message(const cmd::Source& source, const text::Text& message);
    void command_chat(const cmd::Source& source, const ChatMessage& m, u32 chat_type, const text::Text& name,
                      const text::Text* target);
    void to_its_ear(const cmd::Source& source, const text::Text& message);
    // The source a line keeps that is answered when this has long returned: whoever puts one by keeps this. It is the same one,
    // unless a trace hears it (`/debug function`), which is over by then: who asked for that is told. `at_once`: vanilla has the
    // answer before the command returns, so the trace says that here it has not.
    cmd::Source for_later(const cmd::Source& source, bool at_once);
    // ---- /locate (server/commands/locate.cpp): a search for a structure is a worker's, and answered when it is back.
    struct Locating;
    struct LocatingList {
        LocatingList();
        ~LocatingList();
        std::vector<std::unique_ptr<Locating>> waiting;  // in the order they were asked; the first is the one that is out
        bool out = false;                                // a worker has it
        bool stopped = false;                            // the server is closing
    };
    i32 locate_structure(cmd::Invocation& in, std::string_view id, bool tag);
    i32 locate_poi(cmd::Invocation& in, std::string_view id, bool tag, u32 types);
    i32 locate_biome(cmd::Invocation& in, std::string_view id, bool tag, const std::vector<u64>& wanted);
    void send_locating();
    i32 answer_locating(const Locating& l);
    void stop_locating();
    void stop_telling_places();
    static void locate_work(base::Task& t);
    static void locate_done(base::Task& t);
    using LocatedFor = void (*)(Game& g, entity::Handle who, const worldgen::Search& search);
    bool queue_search_for(entity::Handle who, worldgen::Search&& search, LocatedFor found);
    LocatingList locating_;
    // What waits for the places that the maps lead to which a table makes that is read while the server runs: lines of commands,
    // containers (Tables::wait_for_maps, wait_for_chest).
    struct TableWaits {
        TableWaits();
        ~TableWaits();
        struct State;
        std::unique_ptr<State> state;  // (null while nothing ever waited)
    };
    TableWaits table_waits_;
    text::Text entity_name(u32 row) const;   // Entity.getName: what it is called, and by nobody's team
    text::Text display_name(u32 row) const;  // Entity.getDisplayName: ...as its team shows it, with what a click on it does
    bool has_custom_name(u32 row) const {    // Entity.hasCustomName
        const entity::Cold* c = ents_.cold(row);
        return c && !c->name.empty();
    }
    text::Text player_display_name(const std::string& name, const Uuid& uuid) const;
    // (`most`: the bytes of its components, as a tag, that a line may have; the default is for whoever typed a command - a
    // shulker box of 27 banners of 16 layers each is 27 KiB -, a line for everyone gives less.)
    static text::Text item_display_name(const ItemStack& stack, usize most = 32u << 10);
    // (`one`: whoever is found first, whatever order the selector asks for: is there anybody?)
    void select(const cmd::Selector& sel, const cmd::Source& source, bool players_only, std::vector<u32>& slots,
                bool unsorted = false, bool one = false);
    // A TeleportTransition within this dimension: a part that `relatives` names is what is added to the entity's own.
    struct Transition {
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0;
        u32 relatives = 0;
        bool moves = false;  // how it moves when it is there is given: `v`
        double v[3] = {0, 0, 0};
        bool as_passenger = false;  // it goes with what it sits on
    };
    bool teleport(u32 row, double x, double y, double z, u32 relatives, float yaw, float pitch, bool reset_camera = true,
                  const double* moves = nullptr, bool lands = false, bool rides_on = false);
    void move_by(u32 row, const Transition& t, bool lands);
    void teleport_riders(u32 row, const Transition& t);
    void tell_riders(u32 row, const Transition& t);
    Seat carried(u32 row, u32 vehicle) const;
    bool perform_teleport(u32 row, double x, double y, double z, u32 relatives, float yaw, float pitch);
    bool teleport_across(u32 pi, u32 dimension, double x, double y, double z, u32 relatives, float yaw, float pitch);
    void look_at(u32 row, double x, double y, double z, bool from_eyes, u32 at_slot = kNone, bool at_eyes = false);
    void force_set_rotation(u32 row, float yaw, bool relative_yaw, float pitch, bool relative_pitch);
    u32 summon(u32 type, double x, double y, double z, float yaw = 0.0f);
    // ---- an entity out of a tag (server/save/entity_tags.cpp)
    // What hangs on a block (server/entities/hanging.cpp): what a tag says of it beside a frame's `Item` (EntityTag::item).
    struct HungTag {
        i32 pos[3] = {0, 0, 0};  // `block_pos`
        bool has_pos = false, fixed = false;
        u8 dir = 3;       // `Facing`, `facing`
        u8 color = 0;     // a cushion's
        u16 variant = 0;  // a painting's, and one; 0: the tag has none
        i32 turn = 0;     // `ItemRotation`
        float drop_chance = 1.0f;
    };
    struct EntityTag {
        HungTag hung;
        entity::Cold cold;
        std::vector<u8> own_keys;  // what the hooks of its classes read of it (ClassHooks::loaded): a compound, type and payload
        bool has_beam = false, show_bottom = true;  // EndCrystal's `beam_target` and `ShowBottom`
        i32 beam[3] = {0, 0, 0};
        bool has_cold = false;
        // Entity.load of one that is in the world (Game::DataAccess::set_entity) and not of one that was just made: it has had
        // ticks, somebody may see it, and what no tag says of it stays what it is. What it was told as then is not what it is
        // now.
        bool live = false;
        bool has_pose = false, has_villager = false;  // an armor stand's `Pose`, a villager's `VillagerData` is there
        i32 in_love = 0, egg_time = 0;                // Animal's `InLove` and `LoveCause`, Chicken's `EggLayTime`
        i32 scute_time = 0;                           // Armadillo's `scute_time` (its `state` is Cold::state)
        bool has_scute_time = false;
        // LivingEntity's `Brain`: with one, its brain is made anew (makeBrain(packed)) with the memories it kept.
        bool has_brain = false;
        std::vector<SavedMemory> memories;
        Uuid hurt_by{};  // LivingEntity's `last_hurt_by_mob` and `ticks_since_last_hurt_by_mob`
        bool has_hurt_by = false;
        i32 hurt_by_ticks = 0;
        entity::WaypointIcon icon;   // ...its `locator_bar_icon`
        entity::Ref hurt_by_player;  // ...its `last_hurt_by_player` and `last_hurt_by_player_memory_time`
        i32 hurt_by_player_time = 0;
        i32 hurt_time = 0, death_time = 0;  // ...its `HurtTime` and `DeathTime`
        Uuid uuid{};  // Entity's `UUID`, which a new one takes where vanilla's caller lets it: summon's `named`
        bool has_uuid = false;
        i16 creeper_fuse = 30;  // Creeper's `Fuse` and `ExplosionRadius` (what it shows of itself is Cold::monster)
        i8 creeper_radius = 3;
        // A ConversionTracker's (a zombie's `InWaterTime` and `DrownedConversionTime`): readAdditionalSaveData's defaults.
        i32 affliction_time = 0, conversion_time = -1;
        i32 freezing_time = 0, frostbite_time = -1;  // ...and a zombie's other: `FreezingTime`, `FrostbiteConversionTime`
        // What is neutral: NeutralMob's `anger_end_time` (or the old `AngerTime`) and `angry_at`.
        i64 anger_end = -1;
        i32 anger_time = 0;
        Uuid angry_at{};
        bool has_anger_end = false, has_anger_time = false, has_angry_at = false;
        i32 lifetime = 0;                  // Endermite's `Lifetime` (readAdditionalSaveData: "getIntOr("Lifetime", 0)")
        std::optional<std::string> team;   // Entity's `Team`: the one it joins as it is read
        std::optional<entity::Lead> lead;  // Mob's `leash`: whose it is, not looked for yet
        std::optional<entity::Home> home;  // ...its `home_radius` and `home_pos`
        RaiderTag raider;                  // a vindicator's
        DragonTag dragon;                  // a dragon's: DragonPhase, DragonDeathTime, sitting_damage_received
        // Hoglin's `TimeInOverworld` and `CannotBeHunted` (its IsImmuneToZombification is a bit of Cold::monster).
        i32 time_in_overworld = 0;
        bool cannot_be_hunted = false;
        bool has_love_cause = false, has_egg_time = false;
        bool chicken_jockey = false;                // Chicken's `IsChickenJockey`
        bool no_variant = false, no_sound = false;  // its registry has none of what the tag names: what the entity is, it stays
        bool no_trade = false;                      // a zombie villager, and not said what one: its trade stays too
        Uuid love_cause{};
        std::vector<TagAttribute> attributes;  // `attributes`
        std::span<const u8> kept_attributes;   // ...as a chunk keeps them beside the tag (take_kept_attributes)
        std::vector<entity::Active> effects;   // `active_effects`
        bool has_health = false;               // `Health`, as the tag has it: what it may be is the attribute's to say
        float health = 0;
        double motion[3] = {0, 0, 0};
        bool has_motion = false, has_yaw = false, has_pitch = false;  // (of `Rotation`, each that is a number)
        float yaw = 0, pitch = 0;
        double fall_distance = 0;
        bool on_ground = false, no_gravity = false, glowing = false, invisible = false;
        ItemStack item;  // an item entity's stack, its age, its pickup delay, its health
        i32 item_age = 0, pickup_delay = 0, item_health = 5;
        Uuid item_thrower{};                                            // {}: nobody's
        i32 orb_value = 0, orb_count = 1, orb_age = 0, orb_health = 5;  // an experience orb's: Value, Count, Age, Health
        i32 fuse = 80;                                                  // a primed TNT's...
        entity::Ref lit_by;                                             // ...and its `owner`
        world::BlockState falling = 0;  // a falling block's state, the ticks it has fallen, whether it drops
        bool has_falling = false, drop_item = true, cancel_drop = false;
        i32 falling_time = 0;
        bool falling_hurts = false;  // ...HurtEntities, FallHurtAmount and FallHurtMax
        float falling_per_distance = 0;
        i32 falling_most = 40;
        // What flies. Projectile's: Owner, LeftOwner, HasBeenShot; what is thrown has its Item in `item`, and so has
        // a fireball (its acceleration_power is cold); an arrow's: item (in `item` too), weapon, inGround, crit, shake,
        // life, pickup, damage, inBlockState, PierceLevel, SoundEvent; a spectral one's Duration.
        bool shot_has_owner = false, shot_left_owner = false, shot_has_been_shot = false;
        Uuid shot_owner{};
        bool arrow_in_ground = false, arrow_crit = false, arrow_has_block = false;
        i32 arrow_shake = 0, arrow_life = 0, arrow_pickup = 0;
        double arrow_damage = 2.0;
        i32 arrow_duration = kSpectralDuration;
        i8 arrow_pierce = 0;           // `PierceLevel`
        u32 arrow_sound = kNone;       // `SoundEvent`; kNone: ARROW_HIT
        bool trident_dealt = false;    // `DealtDamage`
        i8 explosion_power = 1;        // a LargeFireball's: `ExplosionPower`
        bool skull_dangerous = false;  // a WitherSkull's: `dangerous`
        // FireworkRocketEntity: Life, LifeTime, ShotAtAngle (its FireworksItem is `item`).
        i32 rocket_life = 0, rocket_lifetime = 0;
        bool rocket_at_angle = false;
        world::BlockState arrow_block = 0;
        ItemStack arrow_weapon;
        // A ShulkerBullet's: `Target`, `Dir`, `Steps`, `TXD`, `TYD`, `TZD`.
        Uuid bullet_target{};
        bool bullet_has_target = false;
        u8 bullet_dir = kNoBulletDir;
        i32 bullet_steps = 0;
        double bullet_steer[3] = {0, 0, 0};
        CloudTag cloud;               // an AreaEffectCloud's
        ItemSpawnerTag item_spawner;  // an OminousItemSpawner's
        FangsTag fangs;               // an EvokerFangs's
        BoatTag boat;  // (server/entities/boats.hpp, minecarts.hpp; server/mobs/horses.hpp: each its own file's to fill)
        CartTag cart;
        HorseTag horse;
    };
    static bool read_entity_tag(u32 type, nbt::Tag tag, EntityTag& out, std::string& why);
    static void rebase(EntityTag& tag, i64 ahead);  // (of a record another game wrote: server/portals.cpp)
    void apply_entity_tag(u32 slot, EntityTag&& tag);
    void take_gravity(u32 slot);
    void give_gravity(u32 slot);
    static void keep_untold(const entity::Cold& had, u32 type, EntityTag& tag);
    void keep_untold_trade(u32 row, EntityTag& read) const;
    void apply_shot_tag(u32 slot, EntityTag& tag);
    void falling_told(u32 slot, const EntityTag& tag);
    static bool read_hung_tag(u32 type, nbt::Tag tag, EntityTag& out, std::string& why);
    void apply_hung_tag(u32 slot, EntityTag& tag);
    static bool hung_near(const i32 stored[3], proto::BlockPos at);
    void shot_told(u32 slot, const EntityTag& tag);
    bool shot_tells(u32 slot) const;
    void write_shot_told(u32 slot, nbt::Writer& w) const;
    // `named`: it has the UUID the tag gives it, and is refused, with no `why`, where somebody here has that already.
    u32 summon(u32 type, double x, double y, double z, nbt::Tag tag, std::string& why, float yaw = 0.0f, bool named = false);
    // ...with everybody its tag says rides it (`Passengers`), as /summon and a spawner make one: named, all of them.
    u32 summon_with_riders(u32 type, double x, double y, double z, nbt::Tag tag, std::string& why, float yaw = 0.0f);
    u32 make_tagged(u32 type, double x, double y, double z, EntityTag&& read, float yaw, bool named);
    static bool place_in_tag(nbt::Tag tag, double at[3]);       // Entity.load's Pos; false: it names no place
    bool load_over(u32 slot, nbt::Tag over, std::string& why);  // TypedEntityData.loadInto: a spawn egg's
    void write_cold_tag(u32 row, nbt::Writer& w) const;

    // ---- what the game holds, as the tags vanilla saves it as (server/save/saved_tags.cpp)
    enum class Saved : u8 {
        kOk,
        kNone,     // nothing there to save
        kUnknown,  // a block entity that is kept with no tag: nothing here knows what it saves as
    };
    // BlockEntity.saveWithFullMetadata of the block entity at a block: appended in the network form.
    Saved save_block_entity(i32 x, i32 y, i32 z, base::ByteBuf& out);
    // NbtPredicate.getEntityTagToCompare: Entity.saveWithoutId, and what a player holds as SelectedItem.
    Saved save_entity(u32 row, base::ByteBuf& out);
    void write_saved(u32 row, nbt::Writer& w, u32 depth);
    // `leaves`: with its chunk, or for another dimension (RemovalReason.shouldDestroy is false): nobody is put off it, and
    // nothing falls out. `killed`: by its death (KILLED), of which its effects hear.
    void remove_entity(u32 slot, bool leaves = false, bool killed = false);
    bool destroy_block_with_drops(proto::BlockPos pos);
    bool place_block_input(proto::BlockPos pos, const cmd::BlockArg& block, u32 flags);
    void fill_clone(proto::BlockPos at, world::BlockState state, std::span<const u8> tag);  // (server/commands/clone.cpp)
    void resend_biomes(const std::vector<world::Chunk*>& chunks);                           // (server/commands/fillbiome.cpp)
    u32 find_op(Uuid uuid) const;
    // ServerOpList.add / remove: an operator from now on, or none - here, and (told by this game) everywhere.
    bool set_op(Uuid uuid, std::string_view name, bool op);
    void apply_op(Uuid uuid, std::string_view name, const OpValue& value);

    // ---- a block changes, and what follows from it (server/blocks/block_updates.cpp)
    bool set_block(proto::BlockPos pos, world::BlockState state, u32 flags = kUpdateAll, i32 limit = kUpdateLimit);
    bool remove_block(proto::BlockPos pos);
    bool break_block(proto::BlockPos pos, bool drop, i32 limit = kUpdateLimit, u32 by = kNone);
    // ---- what a block drops (server/items/loot.cpp)
    // `radius`: that of an explosion whose drops decay (LootContextParams.EXPLOSION_RADIUS); null: none. `breaker`: the row of
    // who breaks it - or, of a table that is named, of who has to do with it -, which only a data pack's table can ask about.
    // `gone`: it is a player's to mine, and what is asked of its place is asked of what is left there
    // (ServerPlayerGameMode.destroyBlock).
    void block_drops(world::BlockState state, proto::BlockPos pos, const ItemStack& tool, bool by_entity,
                     std::vector<ItemStack>& out, u32 interact = 0, const float* radius = nullptr, u32 breaker = kNone,
                     bool gone = false);
    void name_after_block_entity(ItemStack& stack, proto::BlockPos pos);
    void copy_block_state(ItemStack& stack, world::BlockState state, u32 property);
    void drop_resources(world::BlockState state, proto::BlockPos pos, const ItemStack& tool = {}, bool by_entity = false,
                        u32 breaker = kNone);
    void spawn_after_break(world::BlockState state, proto::BlockPos pos, const ItemStack& tool, u32 by = kNone,
                           bool drop_experience = true);
    void pop_resource(proto::BlockPos pos, ItemStack stack);
    void pop_resource_from_face(proto::BlockPos pos, u32 face, ItemStack stack);
    void level_event(u32 type, proto::BlockPos pos, i32 data, u32 except = kNone) { tell_level_event(type, pos, data, except); }
    u32 tell_level_event(u32 type, proto::BlockPos pos, i32 data, u32 except = kNone);  // ...and how many it was told to
    // LevelEvent.playParticlesAndSoundDestroyBlock: what breaking `state` looks and sounds like - of a silent one, looks alone.
    void destroy_block_event(u32 row, proto::BlockPos pos, world::BlockState state) {
        level_event(silent(row) ? kLevelEventBlockBits : kLevelEventDestroyBlock, pos, static_cast<i32>(state));
    }
    void spawn_destroy_particles(proto::BlockPos pos, world::BlockState state);
    void update_neighbors_at(proto::BlockPos pos, u32 source_block);
    void update_neighbour_shapes(world::BlockState state, proto::BlockPos pos, u32 flags, i32 limit);
    void add_update(const NeighborUpdate& update);
    void run_updates();
    bool run_next(usize at);
    void neighbor_changed(world::BlockState state, proto::BlockPos pos, u32 source_block);
    world::BlockState update_shape(world::BlockState state, proto::BlockPos pos, u32 direction, proto::BlockPos neighbour_pos,
                                   world::BlockState neighbour);
    world::BlockState shape_beside(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 direction,
                                   proto::BlockPos neighbour_pos, world::BlockState neighbour);
    world::BlockState update_from_neighbour_shapes(world::BlockState state, proto::BlockPos pos);
    void on_place(world::BlockState state, proto::BlockPos pos, world::BlockState old);
    bool can_survive(world::BlockState state, proto::BlockPos pos) const;
    struct StayHere;  // (server/blocks/block_updates.cpp)
    bool touches_water(proto::BlockPos pos) const;
    void schedule_tick(proto::BlockPos pos, world::BlockState state, i32 delay, i32 priority = world::kTickPriorityNormal) {
        world_.schedule_tick(pos.x, pos.y, pos.z, world::block_of(state), delay, priority);
    }
    // LevelTickAccess.hasScheduledTick / willTickThisTick, of the block's own ticks.
    bool has_scheduled_tick(proto::BlockPos pos, world::BlockState state) const {
        return world_.has_scheduled_tick(pos.x, pos.y, pos.z, world::block_of(state));
    }
    bool will_tick_this_tick(proto::BlockPos pos, world::BlockState state) {
        return world_.block_ticks().will_tick(pos.x, pos.y, pos.z, world::block_of(state));
    }
    void update_neighbours_on_block_set(proto::BlockPos pos, world::BlockState old);
    void update_neighbors_at_except(proto::BlockPos pos, u32 source_block, u32 skip);
    void neighbor_changed_at(proto::BlockPos pos, u32 source_block);
    void update_neighbour_for_output_signal(proto::BlockPos pos, u32 source_block);
    void update_indirect_neighbour_shapes(world::BlockState state, proto::BlockPos pos, u32 flags, i32 limit);
    void affect_neighbors_after_removal(world::BlockState old, proto::BlockPos pos, bool moved);
    // ---- redstone: what arrives of a signal (server/redstone/signals.cpp). `dir` is the direction a block is asked
    // about - from whoever asks towards it (SignalGetter.getSignal(pos.relative(d), d)).
    // BlockState.getSignal(level, pos, dir) and getDirectSignal: a row of the state's, or - of dust, a
    // comparator, a trapped chest - what the level says. An int, and nought to fifteen of all but a comparator, which gives
    // what its block entity holds: a tag's `OutputSignal`, or what it read, are any - below nought is none.
    ALWAYS_INLINE i32 signal_of(world::BlockState s, proto::BlockPos pos, u32 dir) const {
        const u32 row = world::state::kSignalRow[s];
        if (LIKELY(row == 0)) return 0;
        if (LIKELY(row != world::state::kSignalDynamic)) return world::state::kSignalRows[row].weak >> (4 * dir) & 15;
        return dynamic_signal(s, pos, dir, false);
    }
    ALWAYS_INLINE i32 direct_signal_of(world::BlockState s, proto::BlockPos pos, u32 dir) const {
        const u32 row = world::state::kSignalRow[s];
        if (LIKELY(row == 0)) return 0;
        if (LIKELY(row != world::state::kSignalDynamic)) return world::state::kSignalRows[row].strong >> (4 * dir) & 15;
        return dynamic_signal(s, pos, dir, true);
    }
    i32 dynamic_signal(world::BlockState s, proto::BlockPos pos, u32 dir, bool direct) const;
    i32 get_signal(proto::BlockPos pos, u32 dir) const;
    bool has_signal(proto::BlockPos pos, u32 dir) const { return get_signal(pos, dir) > 0; }
    i32 direct_signal_to(proto::BlockPos pos) const;
    bool has_neighbour_signal(proto::BlockPos pos) const;
    u32 best_neighbour_signal(proto::BlockPos pos) const;  // (0..15)
    i32 own_or_neighbour_signal(proto::BlockPos pos) const;
    i32 control_input_signal(proto::BlockPos pos, u32 dir, bool only_diodes) const;
    // ---- dust (server/redstone/wire.cpp)
    bool wire_survives(proto::BlockPos pos) const;
    u32 wire_connecting_side(proto::BlockPos pos, u32 dir, bool can_connect_up) const;
    world::BlockState wire_connection_state(world::BlockState state, proto::BlockPos pos) const;
    world::BlockState wire_update_shape(world::BlockState state, proto::BlockPos pos, u32 dir, world::BlockState neighbour) const;
    u32 wire_signal(world::BlockState state, proto::BlockPos pos, u32 dir) const;
    u32 wire_target_strength(proto::BlockPos pos) const;
    bool wire_update_power(proto::BlockPos pos, world::BlockState state);
    void wire_check_corner_change_at(proto::BlockPos pos);
    void wire_update_neighbors_of_neighboring_wires(proto::BlockPos pos);
    void wire_placed(world::BlockState state, proto::BlockPos pos, world::BlockState old);
    void wire_removed(world::BlockState old, proto::BlockPos pos, bool moved);
    void wire_neighbor_changed(world::BlockState state, proto::BlockPos pos);
    void wire_indirect_shapes(world::BlockState state, proto::BlockPos pos, u32 flags, i32 limit);
    Used use_wire(u32 pi, proto::BlockPos pos, world::BlockState state);
    // ---- the torch, the repeater, the observer (server/redstone/diodes.cpp)
    bool torch_has_signal(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos) const;
    void torch_notify_neighbors(proto::BlockPos pos, u32 block);
    bool torch_toggled_too_frequently(proto::BlockPos pos, bool add);
    void tick_redstone_torch(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void diode_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void diode_check_tick_on_neighbor(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool diode_locked(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos) const;
    i32 diode_input_signal(world::BlockState state, proto::BlockPos pos) const;
    i32 diode_alternate_signal(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos) const;
    bool diode_should_turn_on(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos) const;
    void diode_update_neighbors_in_front(world::BlockState state, proto::BlockPos pos);
    void tick_diode(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void diode_placed_by(proto::BlockPos pos);
    void observer_update_neighbors_in_front(world::BlockState state, proto::BlockPos pos);
    void comparator_check_tick_on_neighbor(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    i32 comparator_input_signal(world::BlockState state, proto::BlockPos pos) const;
    i32 comparator_calculate_output(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos) const;
    void comparator_refresh_output(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    i32 comparator_output(proto::BlockPos pos) const;
    // BlockState.getAnalogOutputSignal: what a comparator reads off the block at `pos`, out of its side `direction`. (Any int
    // of a command block's successes and of the shelf of a bookshelf that was last used: a tag says them.)
    i32 analog_output_signal(world::BlockState state, proto::BlockPos pos, u32 direction);
    static u32 container_signal(const ItemStack* const* halves, u32 count, u32 slots);
    // BlockEntity.setChanged: what the container at `pos` holds is not what it was - the comparators that read it hear.
    void container_changed(proto::BlockPos pos);
    u32 new_gadget(proto::BlockPos pos);
    static bool gadget_kind(u32 kind) {
        return kind == proto::gen::block_kind::kComparator || kind == proto::gen::block_kind::kDaylightDetector ||
               kind == proto::gen::block_kind::kGolemStatue || kind == proto::gen::block_kind::kSculkCatalyst ||
               kind == proto::gen::block_kind::kBrushable || kind == proto::gen::block_kind::kPotentSulfur ||
               kind == proto::gen::block_kind::kBell || kind == proto::gen::block_kind::kBeacon ||
               kind == proto::gen::block_kind::kVault || game_master_kind(kind) || decor_kind(kind) ||
               kind == proto::gen::block_kind::kEnchantingTable || kind == proto::gen::block_kind::kBeehive ||
               kind == proto::gen::block_kind::kCommandBlock || kind == proto::gen::block_kind::kSpawner ||
               kind == proto::gen::block_kind::kEndPortal || kind == proto::gen::block_kind::kEndGateway ||
               kind == proto::gen::block_kind::kTrialSpawner || kind == proto::gen::block_kind::kCreakingHeart || ear_kind(kind);
    }
    // ---- the copper golem's statue and the dried ghast (server/blocks/statues.cpp)
    world::BlockState statue_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    Used use_statue(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    static u32 statue_output_signal(world::BlockState state, const world::BlockInfo& info);
    bool golem_stands_still(u32 row, proto::BlockPos pos, u32 pose);
    ItemStack statue_item(proto::BlockPos pos, world::BlockState state);
    world::BlockState dried_ghast_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    void dried_ghast_placed_by(proto::BlockPos pos, world::BlockState state);
    void random_tick_dried_ghast(world::BlockState state, proto::BlockPos pos);
    // ---- the big dripleaf, its stem, the eyeblossom (server/blocks/dripleaf.cpp)
    world::BlockState big_dripleaf_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    world::BlockState dripleaf_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                      world::BlockState neighbour);
    void dripleaf_set_tilt(world::BlockState state, proto::BlockPos pos, u32 tilt, u32 sound);
    void dripleaf_tilt(world::BlockState state, proto::BlockPos pos, u32 tilt, u32 sound);
    void dripleaf_reset_tilt(world::BlockState state, proto::BlockPos pos);
    void tick_dripleaf(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void dripleaf_entity_inside(u32 row, world::BlockState state, proto::BlockPos pos);
    void dripleaf_shot(world::BlockState state, proto::BlockPos pos);
    bool meal_dripleaf(u32 how, world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool eyeblossom_opens(bool open, proto::BlockPos pos) const;
    void eyeblossom_entity_inside(u32 row, const world::BlockInfo& info);
    // ---- the anvil (server/blocks/anvil.cpp; what falls of it: server/blocks/falling.cpp)
    world::BlockState anvil_for_placement(u32 pi, const world::BlockInfo& block) const;
    Used use_anvil(u32 pi, proto::BlockPos pos, u32 hand);
    void on_rename_item(u32 pi, std::string_view name);
    void anvil_taken(u32 pi, i32 cost);
    // ---- suspicious sand and gravel, and the brush (server/blocks/brushing.cpp)
    struct Brushing {           // what a BrushableBlockEntity is while it is brushed, and nothing saves
        u32 gadget;             // whose it is (gadgets_)
        i32 count = 0;          // brushCount
        i8 hit_direction = -1;  // hitDirection: the side of the first stroke; -1: null
        u64 resets_at = 0;      // brushCountResetsAtTick
        u64 cooldown_end = 0;   // coolDownEndsAtTick
    };
    std::vector<Brushing> brushings_;
    Brushing* brushing_of(u32 gadget, bool make);
    void brushable_freed(u32 gadget);
    ItemStack brushable_item(u32 keep) const;
    void set_brushable_item(u32 gadget, const ItemStack& stack);
    void show_brushable(proto::BlockPos pos);
    void unpack_brushable(u32 gadget, proto::BlockPos pos, u32 by, const ItemStack& brush);
    void tick_brushable(world::BlockState state, proto::BlockPos pos);
    bool brush_block(u32 pi, proto::BlockPos pos, u32 direction, const ItemStack& brush);
    bool brush_hit(u32 pi, world::ClipHit& hit);
    Used use_brush(u32 pi, u32 hand);
    void brush_tick(u32 pi, u32 hand, i32 remaining);
    // ---- bundles (server/items/bundles.cpp; in a menu: Menu::bundle_click)
    static constexpr i32 kBundleTicks = 200;  // BundleItem.getUseDuration
    void on_bundle_item_selected(u32 pi, const proto::sb::BundleItemSelected& b);
    void bundle_sound(u32 pi, u32 sound);
    void bundle_tick(u32 pi, u32 hand, i32 remaining);
    void spill_destroyed(const ItemStack& stack, double x, double y, double z);
    // ---- books in a hand (server/items/books.cpp)
    void open_book(u32 pi, u32 hand);
    void on_edit_book(u32 pi, const proto::sb::EditBook& e);
    // ---- what is held up and only seen and heard: a horn, a spyglass (server/items/held_up.cpp)
    static constexpr i32 kSpyglassTicks = 1200;  // SpyglassItem.USE_DURATION
    void play_instrument(u32 pi, const ItemStack& held, u32 hand);
    void raise_spyglass(u32 pi, u32 hand);
    void spyglass_sound(u32 pi, u32 sound);
    // ---- a compass on a lodestone (server/items/compasses.cpp)
    Used use_compass(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    void tick_compass(u32 pi, ItemStack& stack);
    void look_for_lodestone(u32 pi, item::PatchId compass, proto::BlockPos pos);
    static void lodestone_seen(Player& p, item::PatchId compass);
    static void forget_lodestones(Player& p);
    // ---- the debug stick (server/items/debug_stick.cpp)
    bool use_debug_stick(u32 pi, u32 hand, proto::BlockPos pos, bool cycle);
    // ---- the chiseled bookshelf (server/blocks/bookshelves.cpp)
    static constexpr u32 kBookshelfSlots = 6;  // ChiseledBookShelfBlockEntity.MAX_BOOKS_IN_STORAGE
    Used use_bookshelf(u32 pi, proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info, const ItemStack& held,
                       u32 hand);
    void bookshelf_slot_changed(proto::BlockPos pos, u32 slot);
    i32 bookshelf_output_signal(proto::BlockPos pos) const;
    // ---- the ender chest (server/blocks/ender_chests.cpp)
    Used use_ender_chest(u32 pi, proto::BlockPos pos, u32 hand);
    // ---- the jukebox (server/blocks/jukeboxes.cpp)
    static constexpr u32 kJukeboxSlots = 1;  // ContainerSingleItem
    Used use_jukebox(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    void jukebox_set_item(u32 chest, ItemStack stack);
    void jukebox_stop(u32 chest);
    void jukebox_song_changed(u32 chest);
    void jukebox_pop_out(u32 chest);
    void jukebox_removed(u32 chest, bool spill);
    void jukebox_resume(u32 chest, i64 ticks);
    void jukebox_placed(proto::BlockPos pos);
    void tick_jukebox(u32 chest);
    bool jukebox_waits(const Chest& c) const;
    bool jukebox_in_playlist(proto::BlockPos pos) const;
    world::BlockState jukebox_with_mode(world::BlockState state, proto::BlockPos pos) const;
    bool jukebox_loops(u32 chest) const;
    void jukebox_advance(u32 chest, bool replay);
    bool jukebox_plays(proto::BlockPos pos) const;
    u32 jukebox_output_signal(proto::BlockPos pos) const;
    // ---- campfires (server/blocks/campfires.cpp)
    static constexpr u32 kCampfireSlots = 4;  // CampfireBlockEntity.NUM_SLOTS
    world::BlockState campfire_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    world::BlockState campfire_update_shape(world::BlockState state, u32 dir, world::BlockState neighbour) const;
    Used use_campfire(u32 pi, proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info, const ItemStack& held,
                      u32 hand);
    bool campfire_can_light(world::BlockState state) const;
    void campfire_takes_water(world::BlockState state, proto::BlockPos pos);
    void campfire_entity_inside(u32 row, world::BlockState state, const world::BlockInfo& info);
    void tick_campfire(u32 chest);
    // ---- the brewing stand (server/blocks/brewing.cpp)
    static constexpr u32 kBrewingSlots = 5;  // BrewingStandBlockEntity: three bottles, the reagent, the fuel
    void tick_brewing_stand(u32 chest);
    void brew(u32 chest);
    // ---- the lectern (server/blocks/lecterns.cpp)
    static constexpr u32 kLecternSlots = 1;  // LecternBlockEntity.NUM_SLOTS
    world::BlockState lectern_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block) const;
    Used use_lectern(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    void lectern_update_below(proto::BlockPos pos, world::BlockState state);
    void lectern_reset(proto::BlockPos pos, world::BlockState state, bool has_book, u32 by);
    // (`as`: whom the scores in it are asked as of; null: they stay as they are written.)
    void lectern_set_book(u32 chest, ItemStack book, i32 page, const cmd::Source* as = nullptr);
    void lectern_set_page(u32 chest, i32 page);
    void tick_lectern(world::BlockState state, proto::BlockPos pos);
    void lectern_gone(world::BlockState old, proto::BlockPos pos);
    void lectern_removed(u32 chest, world::BlockState old, proto::BlockPos pos);
    u32 lectern_output_signal(world::BlockState state, proto::BlockPos pos) const;
    bool lectern_has_book(u32 chest) const;
    void lectern_button(u32 pi, i32 button);
    // What a client is shown of a block entity whose stacks are seen (getUpdateTag: "saveAllItems(output, items, true)").
    void show_items(proto::BlockPos pos);
    // The block entities of chests_ that tick and are no hopper, crafter or lid: jukeboxes, campfires, brewing
    // stands - those of them that were made before the chest numbered `before`, from where the last call stopped
    // (tick_hoppers asks hopper by hopper, and for the rest at its end).
    void tick_tickers(u32 before);
    // ---- the decorated pot (server/blocks/decorated_pots.cpp)
    static constexpr u32 kPotSlots = 1;  // ContainerSingleItem
    world::BlockState pot_for_placement(u32 pi, proto::BlockPos at) const;
    void show_pot(proto::BlockPos pos);
    Used use_decorated_pot(u32 pi, proto::BlockPos pos, const ItemStack& held, u32 hand);
    world::BlockState pot_will_be_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state);
    void pot_shot(world::BlockState state, proto::BlockPos pos, u32 by);
    void pot_sherds(proto::BlockPos pos, std::vector<ItemStack>& out) const;
    ItemStack pot_item(proto::BlockPos pos);
    void tick_eyeblossom(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, bool random);
    void tick_dried_ghast(world::BlockState state, proto::BlockPos pos);
    // A sound that is an entity's (ClientboundSoundEntityPacket): sent once the tracker has shown the entity.
    struct EntitySound {
        entity::Handle who;
        u32 sound, source;
        float volume, pitch;
        entity::Handle but = 0;  // the player that is not told: its client made the sound itself
    };
    std::vector<EntitySound> entity_sounds_;
    // An entity event of what was made in this tick (Mob.spawnAnim right behind addFreshEntity): as its sounds, sent
    // once the tracker has shown the entity - a vanilla server shows it where it is made (ChunkMap.addEntity).
    struct NewEntityEvent {
        entity::Handle who;
        u8 event;
    };
    std::vector<NewEntityEvent> new_entity_events_;
    void entity_event_of_new(u32 row, u8 event) { new_entity_events_.push_back({ents_.handle(row), event}); }
    void send_new_entity_events();
    void entity_sound(u32 slot, u32 sound, u32 source, float volume, float pitch, u32 but = kNone);
    void entity_sound_now(u32 row, u32 sound, u32 source, float volume, float pitch);
    void send_entity_sounds();
    // ---- cauldrons (server/blocks/cauldrons.cpp)
    Used use_cauldron(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    void lower_cauldron(world::BlockState state, proto::BlockPos pos);
    void melt(proto::BlockPos pos, u32 by, u32 asks);  // what burns in powder snow or in a cauldron (phys::Body::melted)
    // ...all that it was in, taken (`body` may be another's then: the Movers move). `asks`: whose the leave is to do so, where
    // it is another's than `by` (Projectile.mayInteract: who shot it).
    void melt_all(phys::Body& body, u32 by, u32 asks = kNone);
    std::vector<std::array<i32, 3>> melts_;  // (its cells, while it is at it)
    void tick_cauldron(world::BlockState state, proto::BlockPos pos);
    bool cauldron_takes_drip(world::BlockState state, u32 dripped) const;
    u32 cauldron_output_signal(world::BlockState state) const;
    void handle_precipitation(world::BlockState state, proto::BlockPos pos, bool snow);
    // ---- what falls and what freezes (server/precipitation.cpp): ServerLevel.tickChunk's "iceandsnow"
    struct ChunkXz {
        i32 x, z;
    };
    SkyChunks sky_chunks_;  // the chunks the sky may do anything to
    u64 settles_in_ = 0;    // draws_before_hit: how many columns are passed by before the next that is looked at
    // The chunks that may hold a lightning rod (Game::nearest_rod).
    std::vector<ChunkXz> rod_chunks_;
    void look_at_new_chunk(const world::Chunk& c);
    void tick_precipitation();
    void precipitate(const world::Chunk& c, u32 column, bool rains);
    // Level.getBlockRandomPos, of a column: x | z << 4.
    u32 random_column() {
        random_value_ = random_value_ * 3u + 1013904223u;
        const u32 v = random_value_ >> 2;
        return (v & 15) | (v >> 8 & 15) << 4;
    }
    // ---- speleothems: the sulfur spike and the pointed dripstone (server/blocks/speleothems.cpp)
    bool speleothem_tip(world::BlockState state, proto::BlockPos pos, i32 max, proto::BlockPos& tip) const;
    bool drips_through(proto::BlockPos pos, world::BlockState state) const;
    void transfer_fluid(world::BlockState state, proto::BlockPos pos, float chance);
    bool stalactite_over_cauldron(proto::BlockPos cauldron, proto::BlockPos& tip) const;
    u32 stalactite_fluid(proto::BlockPos tip, proto::BlockPos* source) const;
    bool speleothem_holds(const world::BlockInfo& block, proto::BlockPos pos, u32 dir) const;
    u32 speleothem_thickness(const world::BlockInfo& block, proto::BlockPos pos, u32 dir, bool merge) const;
    world::BlockState speleothem_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    world::BlockState speleothem_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir);
    void tick_speleothem(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void drop_stalactite(world::BlockState state, proto::BlockPos pos);
    bool speleothem_starts(const world::BlockInfo& block, proto::BlockPos pos, u32 dir) const;
    bool icicle_melts(proto::BlockPos pos) const;
    bool speleothem_tip_grows(world::BlockState tip_state, proto::BlockPos tip_pos) const;
    void grow_speleothem(const world::BlockInfo& info, proto::BlockPos from, u32 dir);
    void random_tick_speleothem(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- heads and banners (server/blocks/heads.cpp): block entities that are what their item was. Each is a Gadget
    // whose kept tag holds, beside its components, what its class saves - a head's `profile`, `note_block_sound`
    // and `custom_name`, a banner's `patterns` and `CustomName` - as vanilla would write them.
    static bool head_kind(u32 kind) {
        return kind == proto::gen::block_kind::kSkull || kind == proto::gen::block_kind::kWallSkull;
    }
    static bool banner_kind(u32 kind) {
        return kind == proto::gen::block_kind::kBanner || kind == proto::gen::block_kind::kWallBanner;
    }
    static bool decor_kind(u32 kind) { return head_kind(kind) || banner_kind(kind); }
    // ...and the gadgets a client is told of with every change of their block (BlockEntity.getUpdatePacket is their
    // class's own): those, and a copper golem's statue - which shows nothing, an empty tag (show_decor).
    static bool shown_gadget(u32 kind) {
        return decor_kind(kind) || kind == proto::gen::block_kind::kGolemStatue || kind == proto::gen::block_kind::kBrushable ||
               kind == proto::gen::block_kind::kBeacon || kind == proto::gen::block_kind::kVault || game_master_kind(kind) ||
               kind == proto::gen::block_kind::kSpawner || kind == proto::gen::block_kind::kEndGateway ||
               kind == proto::gen::block_kind::kTrialSpawner || kind == proto::gen::block_kind::kCreakingHeart;
    }
    static u32 rotation_segment(float degrees);  // RotationSegment.convertToSegment
    ItemStack banner_item(proto::BlockPos pos);
    // What its class saves (saveAdditional), out of its kept tag: the entries, in vanilla's order.
    void write_decor_entries(u32 kind, u32 keep, nbt::Writer& w) const;
    void show_decor(proto::BlockPos pos);
    void decor_changed(proto::BlockPos pos);
    void decor_from_stack(proto::BlockPos pos, const ItemStack& stack);
    // A component of the block entity at `pos` (BlockEntity.collectComponents), as a patch holds its value.
    bool block_entity_component(proto::BlockPos pos, u32 type, base::ByteBuf& out) const;
    void copy_block_entity_components(ItemStack& stack, proto::BlockPos pos, std::span<const u16> types);
    world::BlockState decor_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                          proto::BlockPos at, bool replacing_clicked) const;
    world::BlockState decor_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir) const;
    void head_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool play_head_note(proto::BlockPos note_block);
    // ---- eggs (server/blocks/eggs.cpp): a turtle's, a sniffer's, frogspawn
    world::BlockState turtle_egg_for_placement(const world::BlockInfo& block, proto::BlockPos at) const;
    void egg_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_egg(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_turtle_egg(world::BlockState state, proto::BlockPos pos);
    void decrease_eggs(world::BlockState state, proto::BlockPos pos);
    void trample_egg(u32 row, proto::BlockPos pos, u32 randomness);
    // ---- what something on it, in it or beside it sets off (server/redstone/detectors.cpp)
    u32 count_entities(const world::Aabb& box, bool living_only);
    void entity_inside(u32 row, proto::BlockPos pos);
    void entities_told(u32 slot);
    // ---- who is in a portal (server/portals.cpp). A portal is known by the class of its block
    // (PortalProcessor.isSamePortal: the Block itself).
    enum class PortalKind : u8 { kNether, kEnd, kGateway };
    void set_inside_portal(u32 row, PortalKind kind, proto::BlockPos pos);
    bool can_use_portal(u32 row) const;
    // Entity.portalProcess, of whatever has one or a cooldown to count (in_portal_): which portal, the block it
    // was in last, how long (PortalProcessor.portalTime), and whether it was in it this tick.
    struct InPortal {
        entity::Handle who = 0;
        proto::BlockPos entry{};
        i32 time = 0;
        PortalKind kind = PortalKind::kNether;
        bool process = false, inside = false;
        bool waits = false;  // it is in locals_: the portal moves it within this dimension, and its place is not there yet
    };
    i32 portal_cooldown(u32 row) const;
    void set_portal_cooldown(u32 row);
    const InPortal* in_portal(u32 row) const;
    // Is a portal still something to whoever is in `slot`? Then it does not go to rest: each tick that finds it in one sets the
    // wait after a portal anew (set_inside_portal), and one that slept in there would go through again as soon as it woke.
    bool portal_counts(u32 slot) const {
        if (LIKELY(in_portal_.empty())) return false;
        const u32 row = ents_.by_slot(slot);
        return row != kNone && in_portal(row) != nullptr;
    }
    InPortal* in_portal(u32 row) { return const_cast<InPortal*>(static_cast<const Game*>(this)->in_portal(row)); }
    // ...and such a one has no tick here: in vanilla it is there within the tick that takes it.
    bool waits_for_exit(u32 row) const {
        if (LIKELY(locals_.empty())) return false;
        const InPortal* st = in_portal(row);
        return st && st->waits;
    }
    InPortal& watch_portal(u32 row);
    void drop_portal(u32 i);
    i32 portal_transition_time(u32 row, PortalKind kind) const;
    bool handle_portal(u32 i);
    void handle_portals(bool players, bool stands = false);
    bool by_portal(u32 slot, bool inside);
    void open_other_side(u32 dimension, const Arrival& a);
    void go_through_portal(u32 row, const InPortal& st);
    void go_through_gateway(u32 row, const InPortal& st);
    void show_end_credits(u32 pi);
    struct Rectangle {  // BlockUtil.FoundRectangle: its lowest corner, and how far it goes along its axis and up
        proto::BlockPos corner{};
        i32 width = 0, height = 0;
    };
    Rectangle largest_rectangle(proto::BlockPos center, u8 axis, world::BlockState state) const;
    void relative_portal_position(const Rectangle& area, u8 axis, u32 row, float width, float height, double out[3]) const;
    void portal_block_changed(proto::BlockPos pos, bool is_portal);
    void index_portals(const world::Chunk& c);
    void load_portals();
    void save_portals();
    bool find_portal(proto::BlockPos near, bool at_once, proto::BlockPos& out, bool& waits);
    bool create_portal(proto::BlockPos origin, u8 axis, u16 had, Rectangle& out);
    bool chunk_held(i32 cx, i32 cz);
    void collision_free_position(double pos[3], float width, float height) const;
    void create_end_platform(proto::BlockPos origin);
    void place_portal_ticket(i32 cx, i32 cz);
    void describe_arrival(u32 row, Arrival& a) const;
    void after_arrival(u32 row, const Placed& at);
    void arrive_here(u32 row, const Arrival& a);
    bool can_teleport(u32 row, u32 to);  // Entity.canTeleport, of its class
    void forget_exit(u32 row);
    void place_locals();
    // An end gateway without an exit, while one is looked for (server/end/gateways.cpp).
    struct GatewaySearch {
        enum Stage : u8 { kBack, kForward, kLook };
        proto::BlockPos entry{};
        Stage stage = kBack;
        i32 left = 0;             // chunkLimit
        double way[2] = {0, 0};   // teleportXZDirectionVector, its x and z...
        double at[2] = {0, 0};    // ...and exitPortalXZPosTentative
        bool has_ground = false;  // the place of the other gateway is known, once what is under it has been looked at
        proto::BlockPos ground{};
    };
    std::vector<GatewaySearch> gateway_searches_;  // (each for as long as somebody waits for it: place_locals)
    bool find_gateway_exit(proto::BlockPos entry, proto::BlockPos& exit);
    bool valid_spawn_in_chunk(const world::Chunk& c, proto::BlockPos& out) const;
    proto::BlockPos tallest_block(proto::BlockPos around, i32 dist, bool allow_bedrock) const;
    // What is no player crosses to another dimension (server/portals.cpp).
    bool cross_entity(u32 row, u32 dimension, const Arrival& arrival);
    u32 riders_cross(u32 slot, u32 dimension, const Arrival& arrival);
    void arrive_mounted();
    bool mount_is_coming(const Traveller& t);
    void sit_again(u32 pi, const Departure& d);
    bool teleport_entity_across(u32 row, u32 dimension, double x, double y, double z, u32 relatives, float yaw, float pitch);
    void mail_crossers();
    void take_crossers(std::unique_ptr<Crossers> came);
    void place_crossers(bool at_once);
    enum class Found : u8 { kPlaced, kWaits, kBounces, kGoesOn };
    struct Coming {  // what arrives, as far as finding its place asks: how large it is, how it was turned and moved
        bool player = false;
        bool spectator = false;
        bool pearl = false;  // a thrown pearl: an end gateway stops it (EndGatewayBlock.getPortalDestination)
        float width = 0, height = 0;
        float yaw = 0, pitch = 0;
        double vx = 0, vy = 0, vz = 0;
        const Player::Respawn* respawn = nullptr;  // a player's place to come back to
    };
    static Coming coming(const Arrival& a, bool player, const Player::Respawn* respawn);
    static void settle_motion(const Coming& who, float yaw, float pitch, u32 relatives, Placed& out);
    static Placed behind(const Seat& seat, const Placed& vehicle);
    Found find_place(Arrival& a, const Coming& who, bool at_once, Placed& out);
    Found place_traveller(Traveller& t);
    bool chunks_here(i32 x0, i32 z0, i32 x1, i32 z1, bool at_once, bool open = false);
    u32 plate_signal_strength(proto::BlockPos pos, const world::BlockInfo& info);
    void plate_check_pressed(proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info, u32 old_signal, u32 by);
    static world::Aabb tripwire_box(world::BlockState state, proto::BlockPos pos);
    void tripwire_update_source(proto::BlockPos pos, world::BlockState state);
    void tripwire_set_pressed(proto::BlockPos pos, bool pressed);
    void hook_calculate_state(proto::BlockPos pos, world::BlockState state, bool being_destroyed, bool can_update,
                              i32 wire_source, world::BlockState wire_source_state, bool has_source_state);
    void hook_emit_state(proto::BlockPos pos, bool attached, bool powered, bool was_attached, bool was_powered);
    void hook_notify_neighbors(u32 block, proto::BlockPos pos, u32 direction);
    world::BlockState note_with_instrument_at(world::BlockState state, proto::BlockPos pos) const;
    void play_note(world::BlockState state, proto::BlockPos pos, u32 by = kNone);
    bool note_block_event(world::BlockState state, proto::BlockPos pos);
    // ---- shelves (server/blocks/shelves.cpp): three stacks that are seen, and - under a signal - a row of up to three
    // shelves that swaps with the hotbar. The stacks are a Chest's.
    static constexpr u32 kShelfSlots = 3;  // ShelfBlockEntity.MAX_ITEMS
    void shelf_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void shelf_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, world::BlockState old);
    void shelf_removed(world::BlockState old, const world::BlockInfo& info, proto::BlockPos pos);
    world::BlockState shelf_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    u32 shelf_output_signal(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 direction) const;
    u32 shelf_connected(proto::BlockPos pos, proto::BlockPos out[5]) const;
    void shelf_set_part(proto::BlockPos pos, u32 part);
    bool shelf_swap_hotbar(u32 pi, proto::BlockPos pos);
    Used use_shelf(u32 pi, proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info, const ItemStack& held,
                   u32 hand);
    // What a client is shown of one (ShelfBlockEntity.getUpdateTag), for its chunk's packet and a block's update.
    void show_shelf(proto::BlockPos pos);
    void bulb_check_and_flip(world::BlockState state, proto::BlockPos pos);
    void update_daylight_detector(world::BlockState state, proto::BlockPos pos);
    void tick_daylight_detectors();
    void detector_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    world::BlockState detector_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                      world::BlockState neighbour);
    void detector_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, world::BlockState old);
    void detector_removed(world::BlockState old, const world::BlockInfo& info, proto::BlockPos pos, bool moved);
    void tick_detector(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    world::BlockState detector_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block,
                                             proto::BlockPos at, bool replacing_clicked) const;
    // BlockBehaviour.triggerEvent: the block at a block event's place answers it; true: the event goes to the clients.
    bool trigger_event(world::BlockState state, proto::BlockPos pos, u8 b0, u8 b1);
    // ---- hoppers, and one container giving to another (server/redstone/hoppers.cpp)
    static u32 container_size(u32 kind);
    // For whoever puts in or takes out: one that is missing is made (block_entity_at), so it is asked ahead of every other view.
    bool container_at(proto::BlockPos pos, ContainerView& out);
    // ...or a cart or a boat that stands there and holds something (HopperBlockEntity.getContainerAt).
    bool entity_container_at(double x, double y, double z, ContainerView& out);
    bool any_container_at(proto::BlockPos pos, double x, double y, double z, ContainerView& out);
    bool any_container_at(proto::BlockPos pos, ContainerView& out);
    static bool view_composter(proto::BlockPos pos, world::BlockState state, ContainerView& out);
    void container_view_changed(const ContainerView& c);
    bool try_move_in_item(u32 from_hopper, ContainerView& c, ItemStack& stack, u32 slot);
    void add_item_to_container(u32 from_hopper, ContainerView& c, ItemStack& stack, u32 face);
    bool hopper_eject(u32 id, proto::BlockPos pos, u32 facing);
    // Who sucks things in (Hopper): a hopper at `pos`, or a cart with one (its slot) - and getLevelX, getLevelY, getLevelZ.
    struct Sucker {
        u32 cart = kNone;
        proto::BlockPos pos{};
        double x = 0, y = 0, z = 0;
    };
    bool sucker_view(const Sucker& by, ContainerView& out);
    bool hopper_suck(const Sucker& by);
    bool hopper_fill_composter(u32 id, ContainerView& to, u32 face);
    bool hopper_empty_composter(const Sucker& by, const ContainerView& from);
    bool hopper_suck_items(const Sucker& by, const world::Aabb& box);
    bool hopper_take_item_entity(const Sucker& by, u32 item_slot);
    bool hopper_try_move(u32 id, proto::BlockPos pos, bool suck, u32 item_slot);
    void tick_hoppers();
    void hopper_check_powered(world::BlockState state, proto::BlockPos pos);
    void hopper_entity_inside(u32 row, proto::BlockPos pos);
    // The crafter (server/redstone/dispensers.cpp)
    void crafter_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void crafter_dispense(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void crafter_dispense_item(u32 id, proto::BlockPos pos, u32 front, ItemStack stack, u32 recipe);
    world::BlockState crafter_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    void tick_crafters();
    // server/redstone/rails.cpp
    friend struct RailState;
    world::BlockState rail_update_dir(world::BlockState state, proto::BlockPos pos, bool first);
    world::BlockState rail_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    void rail_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, world::BlockState old);
    void rail_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 source_block);
    void rail_removed(world::BlockState old, const world::BlockInfo& info, proto::BlockPos pos, bool moved);
    bool rail_find_power(proto::BlockPos pos, world::BlockState state, bool forward, u32 depth) const;
    void detector_rail_check(proto::BlockPos pos, world::BlockState state);
    void detector_rail_entity_inside(u32 row, world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    i32 detector_rail_output(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_detector_rail(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- the dropper and the dispenser (server/redstone/dispensers.cpp)
    void dispenser_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void dispenser_spawn_item(proto::BlockPos pos, u32 facing, ItemStack stack);
    void dispense_from(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool dispenser_insert(u32 id, ItemStack& stack);
    // One go of a dispenser (BlockSource, and `dispensed`): where it is, the block before it, its entry of chests_, the slot that
    // was drawn and what lay in it.
    struct Dispensing {
        proto::BlockPos pos, front;
        u32 facing, chest, slot;
        ItemStack stack;
    };
    bool dispenser_there(const Dispensing& d) const;
    void dispense(Dispensing& d, const proto::gen::dispense::List& list);
    void dispense(Dispensing& d, std::span<const item::DispenseBehavior> own);
    void not_dispensed(const Dispensing& d);
    bool dispensed(Dispensing& d, const proto::gen::dispense::Behavior& does, const item::Sound* sound);
    void dispenser_remainder(Dispensing& d, ItemStack remainder);
    // ...what each does (server/redstone/dispense_items.cpp)
    Dispensed dispense_one(Dispensing& d, const proto::gen::dispense::Behavior& does);
    bool dispense_light(proto::BlockPos front, u32 facing, ItemStack& stack);
    // ---- pistons (server/redstone/pistons.cpp)
    u32 new_moving_piston(proto::BlockPos pos, world::BlockState moved, u32 direction, bool extending, bool source);
    void set_moving_piston(proto::BlockPos pos, world::BlockState moved, u32 direction, bool extending, bool source);
    MovingPiston* moving_piston_at(proto::BlockPos pos);
    void remove_moving_piston(proto::BlockPos pos, u32 data);
    void moving_piston_final_tick(u32 data);
    void tick_moving_pistons();
    void show_moving_piston(u32 data);
    static void write_moving_piston(const MovingPiston& m, nbt::Writer& w);
    bool piston_neighbor_signal(proto::BlockPos pos, u32 push_direction) const;
    void piston_check_if_extend(world::BlockState state, proto::BlockPos pos);
    bool piston_trigger_event(world::BlockState state, proto::BlockPos pos, u8 b0, u8 b1);
    bool piston_move_blocks(proto::BlockPos piston_pos, u32 direction, bool extending, bool sticky);
    void move_collided_entities(u32 data, float new_progress);
    void move_stuck_entities(u32 data, float new_progress);
    void collect_entities(const world::Aabb& box, std::vector<entity::Handle>& out);
    void move_entity_by_piston(u32 row, u32 noclip, u32 movement, double delta);
    void fix_entity_within_piston_base(proto::BlockPos pos, u32 row, u32 direction, double delta_progress);
    // Entity.move(mover, delta) from outside its own tick, for a row of any kind - a player's too.
    void move_entity(u32 row, double dx, double dy, double dz, bool effects);
    // Dimension::moving_shape, answered: PistonMovingBlockEntity.getCollisionShape, ShulkerBoxBlock.getShape.
    static i32 moving_shape_of(const void* game, i32 x, i32 y, i32 z, world::BlockState s, double out[][6]);
    i32 moving_piston_shape(proto::BlockPos pos, double out[][6]) const;
    // ---- shulker boxes (server/blocks/shulker_boxes.cpp)
    i32 shulker_shape(proto::BlockPos pos, world::BlockState state, double out[][6]) const;
    bool shulker_can_open(world::BlockState state, proto::BlockPos pos, const Chest& box) const;
    void shulker_opened(u32 chest, u32 by);
    void shulker_closed(u32 chest, u32 by);
    bool shulker_trigger_event(proto::BlockPos pos, u8 b0, u8 b1);
    void tick_shulker_boxes();
    void shulker_move_collided(const Chest& box, world::BlockState state);
    void shulker_will_be_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state);
    // BlockState.isFaceSturdy(level, pos, direction, SupportType.FULL / CENTER) of the block at `pos`: its state's
    // (world::face_sturdy) - but of a shulker box that is not shut, whose one whole face is the one under its lid
    // (ShulkerBoxBlock.getBlockSupportShape).
    bool face_sturdy_at(proto::BlockPos pos, u32 dir) const;
    bool face_sturdy_center_at(proto::BlockPos pos, u32 dir) const;
    bool shulker_holds(proto::BlockPos pos, world::BlockState state, u32 dir) const;
    void piston_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 source_block);
    bool supports_rigid(proto::BlockPos pos) const;
    void piston_head_removed(world::BlockState old, proto::BlockPos pos);
    // ---- what is switched by a hand (server/redstone/switches.cpp)
    void switch_update_neighbours(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void pull_lever(world::BlockState state, proto::BlockPos pos);
    void press_button(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 by);
    // ---- the hooks of all of them, by kind (server/redstone/redstone.cpp)
    void redstone_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 source_block);
    world::BlockState redstone_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                      proto::BlockPos neighbour_pos, world::BlockState neighbour);
    void redstone_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, world::BlockState old);
    void redstone_removed(world::BlockState old, const world::BlockInfo& info, proto::BlockPos pos, bool moved);
    void tick_redstone(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    world::BlockState redstone_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block,
                                             proto::BlockPos at, bool replacing_clicked) const;
    void redstone_placed_by(u32 pi, proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info);
    Used use_redstone(u32 pi, proto::BlockPos pos, world::BlockState state, const world::BlockInfo& info, const ItemStack& held,
                      u32 hand);
    void redstone_explosion_hit(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void run_block_ticks();
    void tick_block(world::BlockState state, proto::BlockPos pos);
    // ---- fluids flow (server/blocks/fluids.cpp; what a fluid asks of the world is world/fluid.hpp)
    world::FluidRules fluid_rules(u32 family) const;
    void schedule_fluid_tick(proto::BlockPos pos, u32 fluid, i32 delay) {
        world_.schedule_fluid_tick(pos.x, pos.y, pos.z, fluid, delay);
    }
    void run_fluid_ticks();
    void tick_fluid(proto::BlockPos pos, u32 type);
    void spread_fluid(const world::FluidRules& r, proto::BlockPos pos, world::BlockState state, world::FluidState held);
    void spread_to_sides(const world::FluidRules& r, proto::BlockPos pos, world::BlockState state, world::FluidState held);
    void spread_to(const world::FluidRules& r, proto::BlockPos pos, world::BlockState state, u32 dir, world::FluidState becomes);
    i32 spread_delay(const world::FluidRules& r, proto::BlockPos pos, world::FluidState old, world::FluidState becomes);
    bool should_spread_liquid(proto::BlockPos pos, world::BlockState state);
    void liquid_changed(world::BlockState state, proto::BlockPos pos);
    void liquid_shape_changed(world::BlockState state, proto::BlockPos pos, u32 dir, world::BlockState neighbour);
    static bool bubbles_occupy(world::BlockState state);
    static bool bubbles_can_occupy(world::BlockState state);
    void try_schedule_bubbles(proto::BlockPos pos, world::BlockState state, world::BlockState below);
    void update_bubble_column(proto::BlockPos at, world::BlockState occupy, world::BlockState below);
    void bubbles_shape_changed(world::BlockState state, proto::BlockPos pos, u32 dir, world::BlockState neighbour);
    // ---- ice that melts, and ice that cracks (server/blocks/ice.cpp)
    void melt_ice(proto::BlockPos pos);
    void tick_ice(world::BlockState state, proto::BlockPos pos);  // IceBlock.randomTick
    bool slightly_melt(world::BlockState state, proto::BlockPos pos);
    bool fewer_frosted_than(proto::BlockPos pos, u32 limit) const;
    void tick_frosted_ice(world::BlockState state, proto::BlockPos pos);
    void propagate_melting(proto::BlockPos pos, u32 kind);
    i32 crack_delay(u32 kind);
    void brittle_ice_stepped_on(u32 row, proto::BlockPos pos, world::BlockState state);
    bool place_liquid(proto::BlockPos pos, world::BlockState state, world::FluidState fluid);
    u32 pickup_block(proto::BlockPos pos, world::BlockState state, bool creative_player);
    static u32 bucket_filled_sound(u32 taken);
    void try_absorb_water(proto::BlockPos pos);
    bool remove_water_around(proto::BlockPos start);
    void wet_sponge_placed(proto::BlockPos pos);
    void run_random_ticks();
    void random_tick(world::BlockState state, proto::BlockPos pos);
    void tick_spreading(world::BlockState state, proto::BlockPos pos);
    void tick_weathering(world::BlockState state, proto::BlockPos pos);
    void tick_budding_amethyst(proto::BlockPos pos);
    u32 raw_brightness(proto::BlockPos pos) const { return raw_brightness(pos, sky_darken_); }
    u32 raw_brightness(proto::BlockPos pos, i32 darken) const;
    // ---- farmland and what grows on it (server/blocks/crops.cpp)
    bool near_water(proto::BlockPos pos) const;
    void tick_farmland(world::BlockState state, proto::BlockPos pos);
    void turn_to_base_block(world::BlockState state, proto::BlockPos pos, u32 by = kNone);
    void push_entities_up(proto::BlockPos pos, double from);
    void push_entities_up(const world::Aabb& gained);
    void trample(u32 row, proto::BlockPos pos, double distance);
    float growth_speed(u32 block, proto::BlockPos pos) const;
    void tick_crop(world::BlockState state, proto::BlockPos pos);
    void tick_stem(world::BlockState state, proto::BlockPos pos);
    world::BlockState pitcher_crop_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                          world::BlockState neighbour) const;
    bool grow_pitcher_crop(world::BlockState lower, proto::BlockPos pos);
    void tick_pitcher_crop(world::BlockState state, proto::BlockPos pos);
    // ---- what grows by itself (server/blocks/growers.cpp)
    world::BlockState grower_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                    world::BlockState neighbour);
    void tick_grower(world::BlockState state, proto::BlockPos pos);
    Used use_shears(u32 pi, const proto::sb::UseItemOn& u);  // ShearsItem.useOn
    bool meal_grower(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_column(world::BlockState state, proto::BlockPos pos);
    world::BlockState growing_for_placement(const world::BlockInfo& block, proto::BlockPos at);
    bool meal_growing(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool vine_attaches(proto::BlockPos neighbour, u32 dir) const;
    bool vine_holds(proto::BlockPos pos, u32 dir) const;
    u32 vine_updated(u32 faces, proto::BlockPos pos) const;
    world::BlockState vine_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, proto::BlockPos at,
                                         bool replacing_clicked) const;
    void tick_vine(world::BlockState state, proto::BlockPos pos);
    bool few_near(u32 block, proto::BlockPos pos) const;
    u32 bamboo_run(proto::BlockPos pos, i32 dy) const;
    void grow_bamboo(world::BlockState state, proto::BlockPos pos, u32 height);
    world::BlockState bamboo_for_placement(proto::BlockPos at) const;
    bool meal_bamboo(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_mushroom(world::BlockState state, proto::BlockPos pos);
    world::BlockState chorus_plant_at(proto::BlockPos pos) const;
    void tick_chorus_flower(world::BlockState state, proto::BlockPos pos);
    // ---- of the sea: corals, seagrass, sea pickles (server/blocks/water_plants.cpp)
    bool coral_wet(world::BlockState state, proto::BlockPos pos) const;
    void coral_die_tick(world::BlockState state, proto::BlockPos pos);
    world::BlockState coral_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir);
    void tick_coral(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    world::BlockState coral_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                          proto::BlockPos at, bool replacing_clicked) const;
    world::BlockState sea_pickle_for_placement(const world::BlockInfo& block, proto::BlockPos at) const;
    static u32 sea_pickles(world::BlockState state, const world::BlockInfo& info);
    bool meal_seagrass(proto::BlockPos pos, world::BlockState tall);
    bool meal_sea_pickle(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool grow_water_plant(proto::BlockPos pos, u32 face);
    // ---- what lies on a block, hangs from one or clings to one (server/blocks/attached.cpp)
    world::BlockState attached_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                      world::BlockState neighbour);
    void tick_attached(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_snow_layer(world::BlockState state, proto::BlockPos pos);
    bool attached_replaceable(world::BlockState s, const world::BlockInfo& b, u32 item, u32 face, bool clicked) const;
    world::BlockState attached_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                             proto::BlockPos at, bool replacing_clicked) const;
    bool multiface_valid(const world::BlockInfo& block, world::BlockState old, proto::BlockPos at, u32 dir) const;
    world::BlockState multiface_with(const world::BlockInfo& block, world::BlockState old, u32 dir) const;
    world::BlockState mossy_updated(world::BlockState state, proto::BlockPos pos, bool create_sides) const;
    world::BlockState mossy_topper(world::BlockState carpet, proto::BlockPos pos, bool by_chance);
    void mossy_placed(proto::BlockPos pos, world::BlockState state);
    u32 scaffolding_distance(proto::BlockPos pos) const;
    bool scaffolding_bottom(proto::BlockPos pos, u32 distance) const;
    bool scaffolding_place_at(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held, proto::BlockPos& at);
    bool meal_hanging_moss(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool meal_mossy_carpet(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool meal_lichen(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- what answers a click, a hit or a step (server/blocks/clicked.cpp)
    void teleport_dragon_egg(world::BlockState state, proto::BlockPos pos);
    void attack_block(u32 pi, world::BlockState state, proto::BlockPos pos);
    void light_redstone_ore(world::BlockState state, proto::BlockPos pos);
    // How many layers one of the stack would be in this composter: drawn, or worked out.
    i32 compost_layers(const ItemStack& stack, world::BlockState state, proto::BlockPos pos);
    world::BlockState compost(world::BlockState state, proto::BlockPos pos, i32 layers, u32 by);
    world::BlockState take_compost(world::BlockState state, proto::BlockPos pos, u32 by);
    world::BlockState empty_composter(world::BlockState state, proto::BlockPos pos, u32 by);
    // ComposterBlock.getContainer, as a hopper, a dropper, a crafter meet it: what it takes through that face, and what is under
    // it.
    static bool composter_open(const ContainerView& c, u32 face);
    void composter_takes(ContainerView& c, ItemStack& stack, u32 face);
    bool composter_gives(const ContainerView& c, ItemStack& out);
    void tick_clicked(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void clicked_placed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- candles (server/blocks/candles.cpp)
    static u32 candles(world::BlockState state, const world::BlockInfo& info);
    world::BlockState candle_for_placement(const world::BlockInfo& block, proto::BlockPos at) const;
    void extinguish_candle(world::BlockState state, proto::BlockPos pos, u32 by = kNone);
    bool light_candle(world::BlockState state, proto::BlockPos pos);
    void candle_takes_water(world::BlockState state, proto::BlockPos pos);
    void candle_blown(world::BlockState state, proto::BlockPos pos);
    // ---- fire and soul fire (server/blocks/fire.cpp)
    world::BlockState fire_state(proto::BlockPos pos) const;              // BaseFireBlock.getState
    world::BlockState fire_with_age(proto::BlockPos pos, u32 age) const;  // FireBlock.getStateWithAge
    bool fire_valid_location(proto::BlockPos pos) const;                  // FireBlock.isValidFireLocation
    world::BlockState fire_update_shape(world::BlockState state, proto::BlockPos pos) const;
    void fire_placed(world::BlockState state, proto::BlockPos pos, world::BlockState old);
    void tick_fire(world::BlockState state, proto::BlockPos pos);
    void fire_check_burn_out(proto::BlockPos pos, u32 chance, u32 age);
    u32 fire_ignite_odds_at(proto::BlockPos pos) const;
    bool fire_near_rain(proto::BlockPos pos) const;
    bool fire_can_be_placed_at(proto::BlockPos pos, u32 forward);  // BaseFireBlock.canBePlacedAt
    bool can_spread_fire_around(proto::BlockPos pos) const;        // ServerLevel.canSpreadFireAround
    void lava_random_tick(proto::BlockPos pos);                    // LavaFluid.randomTick
    void explosion_fire();                                         // ServerExplosion.createFire, of blown_
    // ---- game events (server/game_events.cpp; docs/conventions/game-events.md): what is done is told to whoever listens
    // about. `who`: GameEvent.Context.sourceEntity, `state`: its affectedState - neither where vanilla says null. One test while
    // nobody listens in this dimension.
    static constexpr world::BlockState kNoState = world::Section::kNoState;
    void game_event(u32 event, double x, double y, double z, u32 who = kNone, world::BlockState state = kNoState) {
        if (UNLIKELY(listeners_.any())) post_game_event(event, x, y, z, who, state, nullptr);
    }
    void game_event(u32 event, proto::BlockPos pos, u32 who = kNone, world::BlockState state = kNoState) {
        if (UNLIKELY(listeners_.any())) post_game_event(event, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, who, state, nullptr);
    }
    // Entity.gameEvent(event) and gameEvent(event, who): where the entity stands, by itself or by another.
    void game_event_of(u32 event, u32 row) { game_event_of(event, row, row); }
    void game_event_of(u32 event, u32 row, u32 who) {
        if (UNLIKELY(listeners_.any())) post_game_event(event, ents_.x[row], ents_.y[row], ents_.z[row], who, kNoState, nullptr);
    }
    void post_game_event(u32 event, double x, double y, double z, u32 who, world::BlockState state, const EventSource* source);
    void tell_game_event(u32 event, proto::BlockPos at, double x, double y, double z);
    void catalysts_hear(proto::BlockPos at, double x, double y, double z, i32 r, u32 who);
    bool somebody_near(proto::BlockPos at, i32 r);
    EventSource event_source(u32 row);
    // ...and of those who go about with a mob (docs/conventions/game-events.md, "A mob that listens").
    bool mob_in_reach(u32 slot, const MobListener& how, proto::BlockPos at, i32 r, bool at_once);
    void tell_mob(u32 slot, const Told& told);
    void enter_mob_ears(u32 slot, Listeners::Kind kind);
    void leave_mob_ears(u32 slot, Listeners::Kind kind);
    // What a tick asks of listeners at the most (server/game_events.cpp), in units of some twenty nanoseconds: of each that is
    // near and listens; of each that would choose what it is told, for its block, a signal at its back and the writing down; and
    // where there is wool about, for the way. All of a cube of ten thousand calibrated sensors are asked for that much, with wool
    // among them; of plain ones, of whom two thousand are near enough, what happens in five places at once - in sixteen without
    // wool.
    static constexpr u32 kMostAsked = 320'000, kAskEar = 3, kAskTaken = 6, kAskWay = 20;
    bool may_ask(u32 weight);
    u64 asked_tick_ = ~0ull;
    u32 asked_ = 0;
    Listeners listeners_;  // every sculk sensor, shrieker and catalyst that is in the world
    // ---- vibrations (server/vibrations.cpp): a sensor and a shrieker, each a Gadget and an entry of ears_
    static bool ear_kind(u32 kind) {
        return kind == proto::gen::block_kind::kSculkSensor || kind == proto::gen::block_kind::kSculkShrieker;
    }
    Ear* ear_of(u32 gadget);
    Ear* ear_at(proto::BlockPos pos);
    void new_ear(u32 gadget, const world::BlockInfo& info);
    void ear_freed(u32 gadget, u32 kind);
    static i32 ear_radius(const world::BlockInfo& info);
    static Listeners::Kind ear_listener(u32 kind) {
        return kind == proto::gen::block_kind::kSculkShrieker ? Listeners::kShriekers : Listeners::kSensors;
    }
    void ear_listens(u32 gadget);
    void ear_state_changed(proto::BlockPos pos);
    static float vibration_distance(const Gadget& g, double x, double y, double z);
    bool would_choose(const Vibrations& v, u32 event, float distance) const;
    bool vibration_audible(u8 flags, u32 who, world::BlockState state) const;
    void sneaks_by(u32 pi, proto::BlockPos at, i32 r, bool sensors, bool wardens);
    void ear_hears(u32 gadget, u32 event, double x, double y, double z, const EventSource& source, i8& wool);
    void schedule_vibration(u32 gadget, u32 event, double x, double y, double z, const EventSource& source);
    void force_vibration(u32 gadget, u32 event, u32 who);
    void wake_ear(Ear& ear);
    void tick_ears();
    void tick_vibrations(u32 gadget, proto::BlockPos pos);
    bool receive_vibration(u32 gadget, proto::BlockPos pos);
    u32 vibration_entity(const EventSource& source);
    bool send_vibration_particle(double x, double y, double z, const proto::cb::LevelParticles::Vibration& way);
    bool show_vibration(const Vibrations& v, const double to[3], const proto::cb::LevelParticles::Vibration& way);
    void ear_changed(proto::BlockPos pos);
    bool dampens_vibrations(u32 row) const;
    bool steps_carefully(u32 row) const;
    // ...a mob that listens: what is told to it, its turn at what is on its way to it (VibrationSystem.Ticker.tick, which its
    // class calls in its tick: false - it is gone), and what its tag says of it (VibrationSystem.Data.CODEC, `listener`).
    void mob_hears(u32 slot, const MobListener& how, const Told& told, const EventSource& source, i8& wool);
    bool tick_mob_ear(u32 slot, u32& row, ai::Mind& m);
    static void write_listener(const Vibrations& v, nbt::Writer& w);
    static Vibrations read_listener(const nbt::Tag& tag);
    static void write_ear(const Ear& ear, bool shrieker, nbt::Writer& w);
    void read_ear_tag(nbt::Tag tag, bool shrieker, Ear& ear);
    void ear_record(u32 gadget, bool shrieker, base::ByteBuf& out) const;
    std::vector<Ear> ears_;  // every sensor and shrieker in the world (gadget ~0: a free entry)
    std::vector<u32> ear_free_;
    std::vector<AwakeEar> awake_ears_,
        waking_ears_;  // those something is on its way to, in the order they were made; the new ones
    std::vector<AwakeEar> merged_ears_;
    u64 ears_made_ = 0;
    // What a tick does for them at the most (tick_ears, ears_may_tell).
    static constexpr u32 kMostAwake = 16384, kMostArrivals = 1024, kMostEarCopies = 16384;
    u32 ears_turn_ = 0, arrivals_left_ = 0;
    bool ears_may_tell();                     // is there anything left of it? Who asks this adds to ears_told_ whom it told
    bool ears_may_tell(proto::BlockPos pos);  // ...and it is told to whoever is near `pos`: they are counted here
    u64 ears_told_tick_ = ~0ull;
    u32 ears_told_ = 0;
    // ---- the sculk sensors (server/blocks/sculk_sensors.cpp)
    world::BlockState calibrated_sensor_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at) const;
    void sensor_placed(world::BlockState state, proto::BlockPos pos, world::BlockState old);
    void sensor_removed(world::BlockState state, proto::BlockPos pos);
    void sensor_update_neighbours(proto::BlockPos pos, world::BlockState state);
    void tick_sensor(world::BlockState state, proto::BlockPos pos);
    void sensor_stepped_on(u32 row, proto::BlockPos pos, world::BlockState state);
    bool sensor_receives(world::BlockState state, proto::BlockPos pos, u32 event, proto::BlockPos at) const;
    static bool sensor_ready(world::BlockState state);  // SculkSensorBlock.canActivate
    void sensor_hears(proto::BlockPos pos, const Vibration& heard, float distance);
    void resonate(proto::BlockPos pos, i32 frequency, u32 who, const EventSource& by);
    i32 sensor_output_signal(world::BlockState state, proto::BlockPos pos);
    // ---- the sculk shrieker, and who was warned (server/blocks/sculk_shriekers.cpp)
    u32 player_behind(u32 row);  // SculkShriekerBlockEntity.tryGetPlayer
    static bool shrieker_ready(world::BlockState state);
    bool shriekers_mind(u32 who, const EventSource* source);
    void shrieker_hears(proto::BlockPos pos, const Vibration& heard);
    void shrieker_stepped_on(u32 row, proto::BlockPos pos);
    bool shrieker_responds(world::BlockState state) const;
    void try_shriek(proto::BlockPos pos, u32 pi);
    void tick_shrieker(world::BlockState state, proto::BlockPos pos);
    void shrieker_gone(u32 gadget, world::BlockState state, proto::BlockPos pos);
    void shrieker_respond(proto::BlockPos pos, world::BlockState state, i32 level);
    void apply_darkness_around(double x, double y, double z, double radius, u32 source = kNone);  // (`source`: a row)
    bool summon_warden(proto::BlockPos start);  // SpawnUtil.trySpawnMob, whose tries are heard. False: there was room nowhere.
    static void tick_warnings(Warnings& w);
    bool try_warn(proto::BlockPos pos, u32 trigger, i32& level);
    // ---- the sculk catalyst (server/blocks/sculk.cpp)
    static constexpr i32 kCatalystRadius = 8;                                      // CatalystListener.getListenerRadius
    void catalyst_hears_death(u32 gadget, u32 row, double x, double y, double z);  // GameEvent.ENTITY_DIE
    i32 death_experience(u32 row);                                                 // LivingEntity.getExperienceReward
    bool should_drop_experience(u32 row) const;
    void add_sculk_cursors(u32 gadget, proto::BlockPos at, i32 charge);
    void tick_catalyst(world::BlockState state, proto::BlockPos pos);
    void tick_catalysts();
    void catalyst_freed(u32 gadget);
    void write_sculk_cursors(const Gadget& g, base::ByteBuf& out) const;
    void save_sculk_cursors(const Gadget& g, nbt::Writer& w) const;
    void load_sculk_cursors(u32 gadget, nbt::Tag cursors);
    std::vector<SculkSpread> spreads_;  // the catalysts something spreads from: walked every tick
    std::vector<SculkCursor> cursor_scratch_;
    // ---- potent sulfur, and its geyser (server/blocks/geysers.cpp): a Gadget whose value is its waitingCountdown
    world::BlockState potent_sulfur_state(world::BlockState state, proto::BlockPos pos, bool& starts) const;
    world::BlockState potent_sulfur_update(world::BlockState state, proto::BlockPos pos);
    void potent_sulfur_placed(world::BlockState state, proto::BlockPos pos);
    bool geyser_gas_source(proto::BlockPos origin, proto::BlockPos& out) const;
    void entities_touching(const world::Aabb& box, bool living_only);
    void geyser_gas(proto::BlockPos source);
    void geyser_countdown(Gadget& g, world::BlockState state, proto::BlockPos pos, proto::BlockPos source);
    void geyser_launch(proto::BlockPos pos, proto::BlockPos source);
    void tick_geysers();
    std::vector<u32> geysers_;      // every potent sulfur that is in the world, as its Gadget (kNone: one that is gone)
    std::vector<u32> geyser_rows_;  // entities_touching's answer
    // ---- the bell (server/blocks/bells.cpp): a Gadget that keeps nothing
    world::BlockState bell_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block,
                                         proto::BlockPos at) const;
    world::BlockState bell_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir);
    bool ring_bell(proto::BlockPos pos, u32 dir, u32 by = kNone);
    bool bell_struck(world::BlockState state, u32 face, double y) const;
    Used use_bell(u32 pi, proto::BlockPos pos, world::BlockState state, u32 hand);
    void bell_shot(world::BlockState state, proto::BlockPos pos, u32 face, double y, u32 by);
    void bell_neighbor_changed(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // One that was rung (BellBlockEntity's fields): while it swings or hums, and as long as it does not look about it again.
    struct RingingBell {
        u32 gadget = ~0u;                     // its Gadget, whose number is this entry and one; ~0: it is gone
        i64 searched = 0;                     // lastRingTimestamp: when it last looked who is about it (`looked`: it has)
        i32 ticks = 0, resonation_ticks = 0;  // ticks, resonationTicks
        bool looked = false, shaking = false, resonating = false;
        std::vector<entity::Handle> near;  // nearbyEntities, of whom anything is asked
    };
    std::vector<RingingBell> bells_;
    RingingBell& ringing_bell(u32 gadget);
    void bell_freed(u32 gadget);
    u32 hears_bell(const RingingBell& bell, entity::Handle who, double distance) const;
    bool bell_rings(proto::BlockPos pos);
    void tick_bells();
    // ---- the beacon (server/blocks/beacons.cpp): a Gadget, and an entry of beacons_
    Beacon* beacon_of(u32 gadget);
    static bool beacon_gives(u32 effect);
    static bool read_beacon_tag(nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep, std::string& why);
    void new_beacon(u32 gadget);
    void beacon_freed(u32 gadget);
    void write_beacon(u32 gadget, nbt::Writer& w);
    void show_beacon(proto::BlockPos pos);
    void store_beacon_effects(u32 gadget);
    void beacon_from_stack(proto::BlockPos pos, const ItemStack& stack);
    i32 beacon_levels(proto::BlockPos pos) const;
    void beacon_effects(proto::BlockPos pos, const Beacon& b);
    void tick_beacons();
    Used use_beacon(u32 pi, proto::BlockPos pos, u32 hand);
    void on_set_beacon(u32 pi, const proto::sb::SetBeacon& s);
    // ---- the spawner (server/blocks/spawners.cpp): a Gadget, and an entry of spawners_ - BaseSpawner as SpawnerBlockEntity has
    // it
    SpawnerState* spawner_of(u32 gadget);
    void new_spawner(u32 gadget);
    void spawner_freed(u32 gadget);
    void tick_spawners();
    void spawner_tick(SpawnerState& s, proto::BlockPos pos);
    void spawner_delay(SpawnerState& s, proto::BlockPos pos);
    SpawnData& spawner_next(SpawnerState& s, proto::BlockPos pos);
    void spawner_set_next(SpawnerState& s, proto::BlockPos pos, i32 next, SpawnData&& own = {});
    u32 spawner_nearby(u32 type, proto::BlockPos pos, i32 range) const;
    // BaseSpawner.load / save: as vanilla's tag. `update`: the tag a client is sent (getUpdateTag: no potentials).
    void read_spawner_tag(nbt::Tag tag, SpawnerState& s, proto::BlockPos pos, bool in_world);
    static void load_spawner(nbt::Tag tag, SpawnerState& s);
    static bool spawner_tag_reads(nbt::Tag tag);
    void write_spawner(const SpawnerState& s, nbt::Writer& w, bool update) const;
    void spawner_record(u32 gadget, base::ByteBuf& out) const;
    void show_spawner(proto::BlockPos pos);
    std::vector<SpawnerState> spawners_;  // every spawner in the world, walked every tick (gadget ~0: a free entry)
    std::vector<u32> spawner_free_;
    // What a spawner makes next, read: kept between ticks, for a spawner that cannot place its mob (a lit room) reads
    // it every tick a player is near, and a buffer and a document made anew each time are two allocations a tick.
    base::ByteBuf spawner_bytes_;
    nbt::Doc spawner_doc_;
    // ...and what either kind of spawner does at the end of a try (spawners.cpp).
    enum class Spawned : u8 { kMade, kBlocked, kCannot };
    Spawned make_spawned(const SpawnData& d, nbt::Tag tag, const double at[3], SpawnReason why, bool rules, u32& slot);
    bool light_allows(const SpawnData& d, proto::BlockPos at) const;
    // ---- the trial spawner (server/blocks/trial_spawners.cpp): a Gadget, and an entry of trial_spawners_
    struct TrialTick;
    TrialSpawner* trial_spawner_of(u32 gadget);
    void new_trial_spawner(u32 gadget);
    void trial_spawner_freed(u32 gadget);
    void trial_spawner_record(u32 gadget, base::ByteBuf& out) const;
    void show_trial_spawner(proto::BlockPos pos);
    void tick_trial_spawners();
    void trial_spawner_tick(TrialSpawner& s, proto::BlockPos pos, world::BlockState block);
    TrialState trial_next_state(TrialTick& t);
    bool trial_can_spawn() const;
    bool trial_in_sight(proto::BlockPos pos, const double from[3]) const;
    const SpawnData& trial_next(TrialTick& t);
    bool trial_has_mob(TrialTick& t);
    void trial_reset_statistics(TrialTick& t);
    bool trial_mob_is_lost(const Uuid& id, proto::BlockPos pos);
    void trial_detect_players(TrialTick& t);
    void trial_become_ominous(TrialTick& t);
    bool trial_spawn_mob(TrialTick& t, Uuid& made);
    bool trial_dispenses(TrialTick& t);
    void trial_drop_item(TrialTick& t);
    void trial_eject(proto::BlockPos pos, std::string_view table);
    std::vector<TrialSpawner> trial_spawners_;  // every one in the world, walked every tick (gadget ~0: a free entry)
    std::vector<u32> trial_spawner_free_;
    // Who is near the one that looks for players, and who of them may have something fall on them: rows, of the moment.
    std::vector<u32> trial_near_;
    std::vector<u32> trial_players_;
    // ---- the bee nest and the beehive (server/blocks/hives.cpp): a Gadget, and an entry of hives_
    // BeehiveBlockEntity.BeeReleaseStatus
    enum class BeeRelease : u8 { kHoneyDelivered, kBeeReleased, kEmergency };
    Hive* hive_of(u32 gadget);
    bool hive_gives_honey(proto::BlockPos pos);
    bool shear_hive(proto::BlockPos pos, const ItemStack& tool);
    void new_hive(u32 gadget);
    void hive_freed(u32 gadget);
    void tick_hives();
    Used use_hive(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    bool smoky(proto::BlockPos pos) const;  // CampfireBlock.isSmokeyPos
    Hive* hive_at(proto::BlockPos pos);     // the one of the block there; null where there is none
    const Hive* hive_seen(proto::BlockPos pos);
    bool bees_stay_in(proto::BlockPos pos) const;  // EnvironmentAttributes.BEES_STAY_IN_HIVE
    bool hive_near_fire(proto::BlockPos pos) const;
    bool hive_blocked(proto::BlockPos pos, world::BlockState state) const;  // its front is
    void enter_hive(u32 slot, proto::BlockPos pos);                         // addOccupant
    void anger_bees_near(proto::BlockPos pos);                              // BeehiveBlock.angerNearbyBees
    // BeehiveBlockEntity.emptyAllLivingFromHive: who leaves leaves; how many did. `pi`: the player who let them out.
    u32 release_bees(proto::BlockPos pos, world::BlockState state, Hive& hive, BeeRelease why, u32 pi = kNone);
    u32 release_bee(proto::BlockPos pos, world::BlockState state, const Hive::Bee& bee, BeeRelease why, const Hive& hive);
    void hive_fire_near(proto::BlockPos pos);  // BeehiveBlockEntity.setChanged: fire about it lets the bees out
    world::BlockState hive_update_shape(world::BlockState state, proto::BlockPos pos, world::BlockState neighbour);
    void hive_from_stack(proto::BlockPos pos, const ItemStack& stack);
    bool hive_bees_component(proto::BlockPos pos, base::ByteBuf& out) const;
    void hive_will_be_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state);
    void hive_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& tool);
    void hive_broken_by(proto::BlockPos pos, world::BlockState state, u32 source);
    // BeehiveBlockEntity.loadAdditional / saveAdditional: its bees and the flower it knows, as vanilla's tag.
    static bool read_hive_tag(nbt::Tag tag, Hive& out);
    void write_hive(const Hive& hive, nbt::Writer& w) const;
    // The tag its record keeps: its bees, its flower and its components - written as it is now (the ticks its bees
    // have been in change with every tick, and are written when the chunk is).
    void hive_record(u32 gadget, base::ByteBuf& out) const;
    std::vector<Hive> hives_;  // every nest and hive in the world, walked every tick (gadget ~0: a free entry)
    std::vector<u32> hive_free_;
    // What a hive a player broke had in it, between its removal and its playerDestroy (Game::destroy_block).
    Hive hive_leaving_;
    // BeePollinateGoal.unreachableFlowerCache, of each bee that has found a flower it cannot get to (BeeOwn::far_flowers): the
    // flowers, as BlockPos.asLong has them, and the game time from which on each is asked for again.
    struct FarFlower {
        i64 at, until;
    };
    std::vector<std::vector<FarFlower>> far_flowers_;
    std::vector<FarFlower> far_flowers_next_;  // (the list a look makes, which takes the place of the one it had)
    std::vector<u32> far_flowers_free_;
    // The tag of a block entity's record or of an entity's, as a chunk is written (hive_record, write_entity).
    mutable base::ByteBuf record_scratch_;
    // While the entities of a chunk are read: the first row that is one of theirs (kNone: none are). To vanilla none of them
    // is in the level before all are made (EntityStorage.loadEntities: a list, which is added afterwards).
    u32 read_from_ = entity::kNone;
    // ---- the portals as blocks (server/blocks/portal_blocks.cpp): what a nether portal is in its frame, the end portal an eye
    // makes, the end gateway's block entity. What crosses through one is server/portals.cpp's.
    bool in_portal_dimension() const;                       // BaseFireBlock.inPortalDimension
    bool light_nether_portal(proto::BlockPos pos);          // BaseFireBlock.onPlace's portal
    bool fire_is_portal(proto::BlockPos pos, u32 forward);  // BaseFireBlock.isPortal
    void random_tick_portal(proto::BlockPos pos);           // NetherPortalBlock.randomTick
    bool player_near_to_spawn(i32 cx, i32 cz) const;        // ServerLevel.anyPlayerCloseEnoughForSpawning
    friend struct PortalLevel;
    void create_portal_blocks(const world::PortalShape& shape);
    world::BlockState nether_portal_update_shape(world::BlockState state, proto::BlockPos pos, u32 dir,
                                                 world::BlockState neighbour);
    void portal_entity_inside(u32 row, const world::BlockInfo& info, proto::BlockPos pos);
    Used use_ender_eye(u32 pi, const proto::sb::UseItemOn& u);         // EnderEyeItem.useOn
    void global_level_event(u32 type, proto::BlockPos pos, i32 data);  // ServerLevel.globalLevelEvent
    // The end gateway: a Gadget, and an entry of gateways_ - its age counts every tick.
    Gateway* gateway_of(u32 gadget);
    Gateway* gateway_at(proto::BlockPos pos);
    void new_gateway(u32 gadget);
    void gateway_freed(u32 gadget);
    void tick_gateways();
    void gateway_changed(proto::BlockPos pos, bool shown);
    static void read_gateway_tag(nbt::Tag tag, Gateway& g);
    static void write_gateway(const Gateway& g, nbt::Writer& w);
    void gateway_record(u32 gadget, base::ByteBuf& out) const;
    void show_gateway(proto::BlockPos pos);
    // What server/portals.cpp asks of a gateway at `pos` (false where there is none): TheEndGatewayBlockEntity.exitPortal
    // (null: false), exactTeleport, isCoolingDown - and triggerCooldown, which sets its cooldown of 40 ticks
    // (COOLDOWN_TIME) and tells its clients so (block event 1, which its triggerEvent answers the same way: `told_at`, where
    // that event goes).
    bool gateway_exit_portal(proto::BlockPos pos, proto::BlockPos& out);
    bool gateway_exact_teleport(proto::BlockPos pos);
    bool gateway_cooling_down(proto::BlockPos pos);
    bool gateway_trigger_event(proto::BlockPos pos, u8 b0);
    void trigger_cooldown(proto::BlockPos pos, proto::BlockPos told_at);
    std::vector<Gateway> gateways_;  // every end gateway in the world, walked every tick (gadget ~0: a free entry)
    std::vector<u32> gateway_free_;
    // ---- the creaking heart (server/blocks/creaking_hearts.cpp): a Gadget, and an entry of hearts_ - whose creaking it is
    // (server/mobs/mob_creaking.cpp), and the blow that is on its way to it.
    bool creaking_active(proto::BlockPos pos) const;  // EnvironmentAttributes.CREAKING_ACTIVE
    bool heart_has_logs(world::BlockState state, proto::BlockPos pos) const;
    world::BlockState heart_state(world::BlockState state, proto::BlockPos pos) const;
    world::BlockState heart_for_placement(const proto::sb::UseItemOn& u, const world::BlockInfo& block, proto::BlockPos at) const;
    void tick_heart_block(world::BlockState state, proto::BlockPos pos);
    CreakingHeart* heart_of(u32 gadget);
    CreakingHeart* heart_at(proto::BlockPos pos);
    void new_heart(u32 gadget);
    void heart_freed(u32 gadget);
    static void read_heart_tag(nbt::Tag tag, CreakingHeart& h);
    static void write_heart(const CreakingHeart& h, nbt::Writer& w);
    void heart_record(u32 gadget, base::ByteBuf& out) const;
    void show_heart(proto::BlockPos pos);
    void heart_changed(proto::BlockPos pos);
    u32 heart_protector(u32 gadget);
    bool has_heart(u32 row);  // of a creaking that is bound to one
    double heart_distance(u32 row, proto::BlockPos pos) const;
    i32 heart_output(u32 gadget);
    i32 heart_analog_signal(world::BlockState state, proto::BlockPos pos);
    void remove_protector(u32 gadget, const DamageSource* source);
    void tick_hearts();
    void heart_tick(u32 gadget, proto::BlockPos pos, world::BlockState state);
    u32 spawn_protector(proto::BlockPos pos);
    void heart_trails(u32 gadget, proto::BlockPos pos, i32 count, bool towards);
    void heart_hurt(u32 gadget);
    bool spread_resin(proto::BlockPos start, proto::BlockPos& placed);
    void heart_experience(u32 pi, world::BlockState state, proto::BlockPos pos);
    void heart_will_be_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state);
    void heart_blown_up(proto::BlockPos pos, world::BlockState state, const DamageSource& blast);
    std::vector<CreakingHeart> hearts_;  // every creaking heart in the world, walked every tick (gadget ~0: a free entry)
    std::vector<u32> heart_free_;
    // ---- command blocks (server/blocks/command_blocks.cpp): a Gadget, and an entry of command_blocks_
    CommandBlockState* command_block_of(u32 gadget);
    CommandBlockState* command_block_at(proto::BlockPos pos);
    void new_command_block(u32 gadget, world::BlockState state);
    void command_block_freed(u32 gadget);
    static bool read_command_block_tag(nbt::Tag tag, CommandBlockState& out, std::string& why);
    void write_command_block(const CommandBlockState& c, nbt::Writer& w) const;
    static void write_base_command_block(const CommandBlockState& c, nbt::Writer& w);  // BaseCommandBlock.save, less its name
    void command_block_record(u32 gadget, base::ByteBuf& out) const;
    void load_command_block(proto::BlockPos pos, nbt::Tag tag, bool in_world);
    void command_block_from_stack(proto::BlockPos pos, const ItemStack& stack);
    // The BaseCommandBlock that is told what its command says: a block's, a cart's - null once that is gone.
    CommandBlockState* command_block_of(const cmd::Source& source);
    text::Text command_block_name(const cmd::Source& source);
    void command_block_said(const cmd::Source& source, const text::Text& message);
    void command_block_schedule(proto::BlockPos pos);
    void command_block_set_automatic(proto::BlockPos pos, bool automatic, bool in_world);
    bool command_block_condition(proto::BlockPos pos);
    // BaseCommandBlock.performCommand, of either: `state()` its state as it is now - a command may move or end it -, `source(s)`
    // createCommandSourceStack.
    template <class State, class From>
    bool perform_command(State&& state, From&& source);
    bool command_block_perform(proto::BlockPos pos);
    bool command_cart_perform(u32 slot);  // MinecartCommandBlock's
    void command_block_chain(proto::BlockPos pos, u32 direction);
    void command_block_tick(world::BlockState state, proto::BlockPos pos);
    void command_block_powered(proto::BlockPos pos, bool powered);
    void command_block_neighbor_changed(world::BlockState state, proto::BlockPos pos);
    world::BlockState command_block_for_placement(u32 pi, const world::BlockInfo& block) const;
    void command_block_placed_by(proto::BlockPos pos, bool with_data);
    Used use_command_block(u32 pi, proto::BlockPos pos, u32 hand);
    void on_set_command_block(u32 pi, const proto::sb::SetCommandBlock& p);
    void on_set_command_minecart(u32 pi, const proto::sb::SetCommandMinecart& p);
    std::vector<CommandBlockState> command_blocks_;
    std::vector<u32> command_block_free_;
    // ---- the enchanting table (server/blocks/enchanting.cpp): a Gadget whose kept tag is its name
    u32 enchanting_shelves(proto::BlockPos pos) const;
    Used use_enchanting_table(u32 pi, proto::BlockPos pos, u32 hand);
    void enchanting_table_from_stack(proto::BlockPos pos, const ItemStack& stack);
    void enchant_button(u32 pi, i32 id);
    // EnchantingTableBlockEntity.loadAdditional: its name, and its components (`with_components`; else `components`).
    static bool read_enchanting_tag(nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep,
                                    std::string& why);
    std::vector<Beacon> beacons_;  // every beacon in the world: walked every tick (kNone: one that is gone)
    // ---- the vault (server/blocks/vaults.cpp): a Gadget, and an entry of vaults_
    Vault* vault_of(u32 gadget);
    void new_vault(u32 gadget);
    void vault_freed(u32 gadget);
    void write_vault(const Vault& v, nbt::Writer& w, bool shared_only) const;
    static bool read_vault(nbt::Tag in, Vault& v);
    void store_vault(const Vault& v);
    void show_vault(proto::BlockPos pos);
    enum class LootDraws : u8 { kSequence, kLevel, kSeed };
    void roll_table(std::string_view name, LootDraws by, const loot::Params& given, std::vector<ItemStack>& out, i64 seed = 0);
    float luck_of(u32 pi) const {  // Player.getLuck
        return static_cast<float>(ents_.attrs.value(ents_.slot[pi], entity::attr::kLuck));
    }
    void eject_upwards(proto::BlockPos pos, ItemStack stack);
    void vault_display(Vault& v, const ItemStack& stack);
    void vault_cycle(Vault& v, u32 state, proto::BlockPos pos);
    void vault_connected(Vault& v, proto::BlockPos pos, double range);
    u32 vault_by_players(Vault& v, proto::BlockPos pos, double range);
    void vault_set_state(u32 gadget, proto::BlockPos pos, world::BlockState from, world::BlockState to);
    void vault_eject(proto::BlockPos pos, ItemStack stack, float progress);
    u32 vault_next(Vault& v, u32 state, proto::BlockPos pos);
    void tick_vaults();
    Used use_vault(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    std::vector<Vault> vaults_;  // every vault in the world: walked every tick (kNone: one that is gone)
    // ---- the blocks of a game master (server/blocks/game_master.cpp): Gadgets whose kept tag is what they save
    static bool game_master_kind(u32 kind) {
        return kind == proto::gen::block_kind::kJigsaw || kind == proto::gen::block_kind::kStructureBlock ||
               kind == proto::gen::block_kind::kTestBlock || kind == proto::gen::block_kind::kTestInstance;
    }
    bool game_master(u32 pi) const;
    void write_game_master(u32 kind, const Gadget& g, world::BlockState state, nbt::Writer& w) const;
    static void write_game_master_defaults(u32 kind, i32 value, world::BlockState state, nbt::Writer& w);
    static bool read_game_master(u32 kind, nbt::Tag in, world::BlockState state, nbt::Tag old, nbt::Writer& w);
    nbt::Tag game_master_entries(proto::BlockPos pos, base::ByteBuf& bytes, nbt::Doc& doc) const;
    template <class F>
    void set_game_master(proto::BlockPos pos, F&& fill, bool told = true);
    void keep_game_master(proto::BlockPos pos, std::span<const u8> entries, bool told = true);  // ...what `fill` wrote
    void show_game_master(proto::BlockPos pos);
    world::BlockState jigsaw_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block) const;
    world::BlockState test_block_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block) const;
    Used use_game_master(u32 pi, proto::BlockPos pos, u32 hand);
    void structure_block_placed_by(u32 pi, proto::BlockPos pos);
    void game_master_neighbor_changed(const world::BlockInfo& info, proto::BlockPos pos);
    void test_block_trigger(proto::BlockPos pos, u32 mode);
    void tick_test_block(world::BlockState state, proto::BlockPos pos);
    u32 test_block_signal(world::BlockState state, proto::BlockPos pos) const;
    void on_set_jigsaw_block(u32 pi, const proto::sb::SetJigsawBlock& p);
    void on_jigsaw_generate(u32 pi, const proto::sb::JigsawGenerate& p);
    void on_set_test_block(u32 pi, const proto::sb::SetTestBlock& p);
    void on_set_structure_block(u32 pi, const proto::sb::SetStructureBlock& p);
    bool structure_corners(proto::BlockPos self, std::string_view name, i32 offset[3], i32 size[3]);
    void on_test_instance_action(u32 pi, const proto::sb::TestInstanceBlockAction& p);
    std::shared_ptr<TestRun> tests_;  // the run of tests that is in this dimension just now (TestRunner); null: none is
    u32 structures_out_ = 0;          // templates that a worker is writing (Structures::to_disk), or reading (Packs::reads_first)
    struct SignalLoads {              // structures that signals have had loaded in this tick (Structures::may_load_by_signal)
        u64 tick = 0;
        u32 count = 0;
        std::vector<proto::BlockPos> said;  // where they were too many once: each is in the log once
    } signal_loads_;
    // ---- trees in the live world (server/blocks/trees.cpp)
    bool live_begin(proto::BlockPos around, bool whole = false, bool brings = false);
    bool live_place(u32 feature, proto::BlockPos origin, bool is_placed);
    world::BlockState live_block(proto::BlockPos pos);
    void live_set(proto::BlockPos pos, world::BlockState state, u32 flags);
    u32 live_biome(proto::BlockPos pos);
    u32 live_int(u32 bound);
    float live_float();
    void live_end();
    bool grow_feature(u32 feature, proto::BlockPos origin);
    static bool features_of_packs();
    static bool feature_is_there(u32 row);
    // ...and one no table has a row for, which who asks places itself (the dragon's fight: server/end/fight.cpp).
    using LivePlacer = std::function<void(worldgen::Decorator& decorator)>;
    bool live_run(proto::BlockPos around, const LivePlacer& place);
    // ...and anything at all of it, with whatever comes with it (`/place`: server/commands/place.cpp).
    using LiveMaker = std::function<bool(LiveWork& with)>;
    bool live_run_whole(proto::BlockPos around, LiveNotes* notes, const LiveMaker& make);
    void live_rest();
    worldgen::PlaceWorld place_world();  // the world as a structure is asked to stand in it (worldgen/place.hpp)
    bool meal_azalea(world::BlockState state, proto::BlockPos pos);
    static i32 feature_of(const world::BlockInfo& info);
    void meal_grass(world::BlockState state, proto::BlockPos pos);
    void meal_nylium(proto::BlockPos above);
    // ---- bone meal on what has no kind of its own for it, and flower pots (server/blocks/bone_meal.cpp, server/blocks/pots.cpp)
    bool meal_other(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    void tick_pot(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    bool flowers_near(proto::BlockPos pos) const;
    bool sapling_square(world::BlockState state, proto::BlockPos pos, proto::BlockPos& corner) const;
    bool grow_tree(u32 grower, world::BlockState state, proto::BlockPos pos);
    void advance_tree(world::BlockState state, proto::BlockPos pos);
    world::BlockState propagule_for_placement(const world::BlockInfo& block, proto::BlockPos at) const;
    world::BlockState leaves_updated(world::BlockState state, proto::BlockPos pos) const;
    world::BlockState leaves_for_placement(const world::BlockInfo& block, proto::BlockPos at) const;
    world::BlockState tree_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                  world::BlockState neighbour);
    void tick_leaves(world::BlockState state, proto::BlockPos pos);
    void tick_tree(world::BlockState state, proto::BlockPos pos);
    bool meal_tree(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos);
    // ---- golems out of blocks (server/blocks/golems.cpp)
    void try_spawn_golem(proto::BlockPos pos);
    void try_spawn_wither(proto::BlockPos pos);
    void make_invulnerable(u32 row);  // WitherBoss.makeInvulnerable (server/mobs/mob_wither.cpp)
    bool dispense_golem_head(proto::BlockPos at);
    bool dispense_wither_head(proto::BlockPos at, u32 facing, u32 item);
    void recheck_chest(proto::BlockPos pos);
    world::BlockState chest_update_shape(world::BlockState state, u32 dir, world::BlockState neighbour) const;
    bool copper_chest_may_weather(world::BlockState state, proto::BlockPos pos) const;
    bool chest_other_half(world::BlockState state, proto::BlockPos pos, proto::BlockPos& other) const;
    // ...if that is one. **Whoever takes something of the other half asks this**: half a chest may stand beside anything.
    bool chest_pair(world::BlockState state, proto::BlockPos pos, proto::BlockPos& other) const {
        return chest_other_half(state, pos, other) && is_other_half(state, other);
    }
    bool is_other_half(world::BlockState state, proto::BlockPos other) const;
    // ---- blocks whose state is their shape: slabs, stairs, fences, panes, walls... (server/blocks/block_shapes.cpp)
    world::BlockState shaped_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                           proto::BlockPos at, bool replacing_clicked) const;
    world::BlockState shaped_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                    world::BlockState neighbour) const;
    u32 stairs_shape(u32 facing, bool top, proto::BlockPos pos) const;
    static bool slab_can_be_replaced(world::BlockState state, const ItemStack& held, const proto::sb::UseItemOn& u,
                                     bool replacing_clicked);
    // ---- what opens: gates, trapdoors, doors (server/blocks/openables.cpp)
    world::BlockState openable_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                             proto::BlockPos at, bool replacing_clicked) const;
    world::BlockState openable_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                      world::BlockState neighbour) const;
    void door_placed(proto::BlockPos at, world::BlockState state);
    bool door_may_weather(world::BlockState state) const;
    void open_sound(const world::BlockInfo& info, proto::BlockPos pos, bool opening, u32 but);
    void set_door_open(u32 row, proto::BlockPos pos, bool open);
    void toggle_trapdoor(world::BlockState state, proto::BlockPos pos, u32 but);
    void openable_neighbor_changed(world::BlockState state, proto::BlockPos pos, u32 source_block);
    void explosion_hit(world::BlockState state, proto::BlockPos pos);
    // ---- blocks of two halves: tall plants, and what a door shares with them (server/blocks/double_plants.cpp)
    static bool two_halves(u32 kind);
    static bool double_plant(u32 kind);
    static bool upper_half(world::BlockState state, const world::BlockInfo& info);
    void clear_for_upper_half(proto::BlockPos at);
    world::BlockState double_plant_for_placement(u32 pi, const world::BlockInfo& block, u32 kind, proto::BlockPos at) const;
    void double_plant_placed(proto::BlockPos at, world::BlockState state);
    world::BlockState double_plant_update(world::BlockState state, const world::BlockInfo& info, proto::BlockPos pos, u32 dir,
                                          world::BlockState neighbour) const;
    void prevent_drop_from_bottom_part(u32 pi, proto::BlockPos pos, world::BlockState state);
    // ---- beds (server/blocks/beds.cpp)
    static u32 bed_facing(world::BlockState state, const world::BlockInfo& info);
    static u32 bed_other_half(world::BlockState state, const world::BlockInfo& info);
    world::BlockState bed_for_placement(u32 pi, const world::BlockInfo& block) const;
    void bed_placed(proto::BlockPos at, world::BlockState state);
    static world::BlockState bed_update(world::BlockState state, const world::BlockInfo& info, u32 dir,
                                        world::BlockState neighbour);
    void bed_will_be_destroyed(u32 pi, proto::BlockPos pos, world::BlockState state);
    bool bed_rule_allows(u32 rule) const;
    u32 bed_rule(const world::BlockInfo& info, proto::BlockPos pos) const;  // (server/packs/places.cpp)
    text::Text bed_message(const world::BlockInfo& info, proto::BlockPos pos) const;
    void destroy_bed(proto::BlockPos pos);
    void destroy_bed_on_use(proto::BlockPos head, world::BlockState state);
    const char* start_sleep_in_bed(u32 pi, proto::BlockPos head, world::BlockState state);
    bool start_sleeping(u32 pi, proto::BlockPos head);
    void stop_sleep_in_bed(u32 pi, bool forceful, bool update_list);
    void tick_sleep(u32 pi);
    // LivingEntity.isSleeping: in a bed - or as its class has it (a fox lies down where it stands: ClassHooks::sleeps).
    bool sleeping(u32 row) const { return ents_.sleeping(row) || sleeps_as_it_is(row); }  // (a player's type has no such hook)
    bool sleeps_as_it_is(u32 row) const;                                                  // (server/mobs/class_hooks.cpp)
    void resend_position(u32 pi);
    void await_answer(u32 pi);
    void send_support_blocks(u32 pi, const double at[3]);
    bool block_entity_shows(proto::BlockPos pos, proto::cb::BlockEntityData& out) const;
    void reset_position(u32 pi);
    void go_back(u32 pi);
    bool moved_too_quickly(u32 pi, const double to[3]);
    bool may_say(Player::Said& said, std::string& more);
    void say_moved(u32 pi, Player::Said& said, const char* how);
    void say_moved(u32 pi, Player::Said& said, const char* how, double x, double y, double z);
    bool awaits_answer(u32 pi);
    void put_back(u32 pi, const phys::Motion& goes, const double from[3], bool up_or_down, bool jumped, bool sprinting);
    void pay_jump(u32 pi, bool sprinting);
    void came_down(u32 pi);
    bool floats(u32 pi, double up, bool stood, bool glides);
    double gravity_of(u32 row) const;
    void tick_aloft();
    // ...and whoever else sleeps: a villager, and what a tag says does.
    double sleep_height(proto::BlockPos at) const;
    bool put_to_bed(u32 row, proto::BlockPos bed);
    bool lie_down(u32 row, proto::BlockPos bed);
    void get_up(u32 row);
    void tick_lying(u32 slot, bool first_tick);
    // Who was put into its bed or out of it since its last tick began, and where it was then. setPos leaves where a tick began
    // (`xo`, `zo`), and what is put elsewhere in a tick of its own has moved, to its body and its head (BodyRotationControl).
    struct Laid {
        u32 slot = kNone;
        double x = 0, z = 0;
    };
    Laid laid_;
    void was_here(u32 row);
    u32 villager_in_bed(proto::BlockPos bed) const;
    bool find_stand_up_position(proto::BlockPos head, u32 forward, float yaw, u32 type, double out[3]) const;
    bool safe_dismount_location(proto::BlockPos at, bool check_dangerous, u32 type, double out[3]) const;
    void set_respawn_position(u32 pi, proto::BlockPos pos, float yaw, float pitch, bool forced, bool show_message,
                              u32 dimension = kNone);
    bool respawn_chunks_ready(proto::BlockPos pos);
    // ...`uses_it`: consumeSpawnBlock, a charge of an anchor.
    bool find_respawn_place(const Player::Respawn& r, bool uses_it, double out[3], float& yaw, float& pitch);
    bool stand_beside_anchor(proto::BlockPos pos, double out[3]) const;  // (server/blocks/clicked.cpp)
    void update_sleeping_player_list();
    void tick_sleep_status();
    bool can_sleep_through_nights() const { return sleep::can_sleep_through_nights(sleeping_percentage_); }
    bool climbable(proto::BlockPos pos) const;  // LivingEntity.onClimbable (server/entities/damage.cpp)
    bool on_climbable(u32 pi) const;            // ...of a player: not of who flies, or watches, or glides through a vine
    bool has_wings(u32 pi) const;
    // Which chunks are simulated (server/chunks.cpp).
    void move_simulation(bool had, i32 old_cx, i32 old_cz, bool has, i32 cx, i32 cz);
    // TicketType.PORTAL, ENDER_PEARL: the chunks within `radius` of (cx, cz) stay in the world, and run (Game::place_ticket),
    // for `left` ticks more.
    struct Ticket {
        i32 cx = 0, cz = 0, radius = 0, left = 0;
        // ServerChunkCache's level of it: 33 - radius at the middle, one more a chunk; at 31 entities tick, at 32 blocks do.
        i32 entities() const { return radius - 2; }
        i32 blocks() const { return radius - 1; }
        i32 held() const { return radius + 1; }  // ...of which those need two about them in the world (Dimension::promote_around)
    };
    void place_ticket(i32 cx, i32 cz, i32 radius, i32 ticks);
    void run_ticketed(const Ticket& t, i32 by);
    void tend_tickets();
    bool ticketed(i32 cx, i32 cz, bool its_own = false) const {
        return UNLIKELY(!tickets_.empty() || !forced_.empty()) && held_by_ticket(cx, cz, its_own);
    }
    bool held_by_ticket(i32 cx, i32 cz, bool its_own) const;
    // TicketType.FORCED: `/forceload` (server/forced_chunks.hpp).
    bool force_chunk(i32 cx, i32 cz, bool on);
    bool only_held(const world::Chunk& c) const;
    void note_still(world::Chunk& c, bool still);
    void wake_in(const world::Chunk& c);
    void load_forced(std::span<const i64> kept);
    bool somebody_has(i32 cx, i32 cz) const;  // hasChunk: it is in the world, and for somebody - not only not gone yet
    i32 simulated_radius() const;
    void simulate_adopted(world::Chunk& c);

    // ---- falling blocks (server/blocks/falling.cpp)
    struct Falling {                   // what a FallingBlockEntity has beyond its row of the entity table: by entity slot
        i32 time = 0;                  // FallingBlockEntity.time
        bool drop_item = true;         // dropItem
        bool cancel_drop = false;      // cancelDrop
        bool blocks_building = false;  // Entity.blocksBuilding: set for a block that fell, not for one that was summoned
        bool alive = false;
        bool hurts = false;             // hurtEntities (setHurtsEntities): a stalactite's tip
        float damage_per_distance = 0;  // fallDamagePerDistance
        i32 damage_max = 40;            // fallDamageMax
    };
    void falling_hurts(u32 slot, const double pos[3], world::BlockState on, double distance);
    u32 fall(proto::BlockPos pos, world::BlockState state);
    u32 add_falling(Uuid uuid, world::BlockState state, double x, double y, double z, i32 time, bool fell);
    void tick_falling(u32 slot, u32 row);

    // ---- block entities and the menus on them (server/blocks/block_entities.cpp)
    Used use_block(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand, u32 face);
    // What use_block returns of a block that has both hooks, where it was its useItemOn that took the click (a disc into a
    // jukebox; the one that is taken out is useWithoutItem's). Of the off hand it is always, and of a block that has only the
    // one.
    Used of_item(Used used) {
        item_took_ = true;
        return used;
    }
    Used use_openable(u32 pi, proto::BlockPos pos, world::BlockState state, u32 hand);
    Used use_bed(u32 pi, proto::BlockPos pos, world::BlockState state, u32 hand);
    Used use_pot(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held,
                 u32 hand);  // (server/blocks/pots.cpp)
    static bool has_glow_berries(world::BlockState state);
    void pick_berries(proto::BlockPos pos, world::BlockState state, u32 who);
    Used use_grower(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held,
                    u32 hand);  // (server/blocks/growers.cpp)
    // ---- buckets (server/items/buckets.cpp)
    Used use_bucket(u32 pi, const ItemStack& held, u32 hand);
    Used use_clicked(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held,
                     u32 hand);  // (server/blocks/clicked.cpp)
    Used use_candle(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held,
                    u32 hand);  // (server/blocks/candles.cpp)
    Used use_lighter(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    void lighter_sound(proto::BlockPos at, bool charge, u32 source);
    bool candle_on_cake(u32 pi, proto::BlockPos pos, const ItemStack& held, u32 hand);
    bool eat_cake(u32 pi, proto::BlockPos pos, world::BlockState cake);
    Used place_on_water(u32 pi, const ItemStack& held, u32 hand);
    bool can_be_replaced(u32 pi, world::BlockState s, const ItemStack& held, const proto::sb::UseItemOn& u, bool clicked) const;
    bool gives_way(world::BlockState s) const;
    Used use_equippable(u32 pi, const ItemStack& held, u32 hand);
    // `left`: what `made` is by then, for who goes on asking it as vanilla does - the stack in the hand or on the ground, but
    // nothing of one that went into the inventory (Inventory.add takes it all).
    void filled_result(u32 pi, u32 hand, ItemStack made, bool limit_creative = true, ItemStack* left = nullptr);
    world::ClipHit pov_hit(u32 pi, world::ClipFluid fluid_mode) const;
    bool empty_bucket(u32 pi, u32 content, proto::BlockPos pos, const world::ClipHit* hit, u32 fish_sound = 0);
    bool empty_snow_bucket(proto::BlockPos pos);
    // ---- a bucket with somebody in it, and who goes into one (server/items/mob_buckets.cpp)
    Used use_mob_bucket(u32 pi, const ItemStack& held, u32 hand);
    Dispensed dispense_mob_bucket(proto::BlockPos front, const ItemStack& stack);
    bool let_out_of_bucket(u32 pi, const ItemStack& stack, proto::BlockPos at);
    void load_from_bucket(u32 row, nbt::Tag tag);
    Used take_into_bucket(u32 pi, u32 row, u32 hand, const ItemStack& held);
    bool save_to_bucket(u32 row, ItemStack& bucket) const;
    static bool can_lock_age(u32 type, u32 item);
    void lock_age(u32 pi, u32 row, u32 hand);
    i32 figure(u32 row) const;
    void set_figure(u32 row, i32 figure);
    void set_from_bucket(u32 row);
    void take_bucketed_components(u32 row, const ItemStack& stack);
    static void read_bucketed_tag(u32 type, nbt::Tag tag, entity::Cold& c);
    void bucketed_loaded(u32 row);
    void write_bucketed_tag(u32 row, nbt::Writer& w, bool all) const;
    // Is a body of this type as large as Cold::figure says (entity::body_scale)?
    static constexpr bool sized_by_figure(u32 type) {
        return type == proto::gen::entity_type::kSalmon || type == proto::gen::entity_type::kPufferfish;
    }
    // ---- a block made another by an item: wax, an axe (server/items/transformers.cpp)
    Used use_honeycomb(u32 pi, const proto::sb::UseItemOn& u);
    bool wax_block(proto::BlockPos pos, world::BlockState& waxed);
    Used use_bone_meal(u32 pi, const proto::sb::UseItemOn& u);  // (server/blocks/crops.cpp)
    bool grow_crop(proto::BlockPos pos);
    void charge_anchor(proto::BlockPos pos, world::BlockState state, u32 by);  // (server/blocks/clicked.cpp)
    Used transform_block(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    // (`transformer`: its number in minecraft:block_transformer.)
    bool transform_by_nobody(u32 transformer, proto::BlockPos pos, u32 face, ItemStack& stack);
    bool transform_at(u32 transformer, proto::BlockPos pos, u32 face, const ItemStack& held, u32 pi, u32 hand, ItemStack* theirs);
    // What a transform makes of a block, whoever says it: the jar's rows, or a data pack (Library::transformers).
    struct Transformed {
        world::BlockState into = world::kAir;
        item::Sound sound;
        u32 level_event = 0;
        u32 loot = 0;                        // a row of gen::loot::kInteractTables; 0: none
        const std::string* table = nullptr;  // ...or a table by its name
        bool from_neighbors = true, copper_chest = false, drop_at_face = false, consume = true;
        i32 item_damage = 0;
    };
    bool transform_by_rows(u32 transformer, world::BlockState old, proto::BlockPos pos, u32 face, Transformed& out) const;
    bool transform_by_packs(const packs::BlockTransformers& all, u32 transformer, proto::BlockPos pos, u32 face,
                            Transformed& out);
    u64 transform_tick_ = ~0ull;  // the tick that is counted: what its clicks may still ask of a pack's transformers
    i64 transform_left_ = 0;
    packs::Draws provider_draws();  // the level's source, as what packs draw by asks it (server/packs/int_provider.hpp)
    // EnchantmentHelper.enchantItemFromProvider(stack, registries, provider, difficulty, random): one of
    // VanillaEnchantmentProviders (packs::kMobSpawnEquipment...). `special`: the difficulty's multiplier where that mob stands.
    void enchant_by(u32 provider, ItemStack& stack, float special);
    // ---- spawn eggs (server/items/spawn_eggs.cpp)
    Used use_spawn_egg(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    Used use_spawn_egg(u32 pi, const ItemStack& held);
    struct EggType {
        u32 type = 0;
        std::span<const u8> rest;  // the rest of its ENTITY_DATA: a tag
        bool ok = false;
        bool says() const { return rest.size() > 2; }  // ...with something in it: not "10 0", an empty compound
    };
    static EggType egg_type(const ItemStack& held);
    bool can_spawn(u32 type) const;
    void take_stack_components(u32 row, const ItemStack& stack);
    // What a stack's component names by its id - an entry of a registry, a constant of an enum -, below `bound`; -1: nothing.
    static i32 stack_id(const ItemStack& stack, u32 component, u32 bound);
    Used hatch_egg(u32 pi, const ItemStack& held, const EggType& egg, proto::BlockPos at, bool try_move_down, bool moved_up);
    u32 hatch(u32 pi, const ItemStack& held, const EggType& egg, proto::BlockPos at, bool try_move_down, bool moved_up,
              const float* turned = nullptr);
    double place_to_hatch(u32 type, proto::BlockPos at, bool moved_up);
    // Armor stands (server/entities/armor_stands.cpp)
    Used place_armor_stand(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held);
    bool dispense_armor_stand(proto::BlockPos at, u32 facing, const ItemStack& stack);
    Used use_armor_stand(u32 pi, u32 row, u32 hand, double y);
    Used use_egg_on_spawner(u32 pi, proto::BlockPos pos, const EggType& egg);        // server/blocks/spawners.cpp
    Used use_egg_on_trial_spawner(u32 pi, proto::BlockPos pos, const EggType& egg);  // server/blocks/trial_spawners.cpp
    // ---- signs (server/blocks/signs.cpp)
    static bool sign_kind(u32 kind);
    static u32 sign_facing(world::BlockState s);    // of the two that hang on a wall: a Direction
    static u32 sign_rotation(world::BlockState s);  // of the two that do not: sixteenths of a turn
    u32 new_sign(proto::BlockPos pos);
    void write_sign_tag(const Sign& sign, nbt::Writer& w) const;
    static std::span<const u8> sign_side(const Sign& sign, u32 side);  // SignText of the front (0) or the back, in the wire form
    void show_sign(u32 data);
    void sign_changed(u32 data);
    bool sign_front_faces(u32 pi, const Sign& sign) const;
    void open_sign_editor(u32 pi, u32 data, bool front);
    void tick_signs();
    void sign_placed(u32 pi, proto::BlockPos pos);
    void on_sign_update(u32 pi, const proto::sb::SignUpdate& u);
    Used use_sign(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& held, u32 hand);
    world::BlockState sign_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                         proto::BlockPos at, bool replacing_clicked) const;
    world::BlockState chest_for_placement(u32 pi, const world::BlockInfo& block, proto::BlockPos at, u32 face) const;
    world::BlockState copper_chest_at(const world::BlockInfo& block, u32 facing, proto::BlockPos at) const;
    void open_menu(u32 pi, Menu::Kind kind, u32 menu_type, std::span<const u8> title, u32 rows, u32 slots = 0,
                   bool crafter = false, bool shulker = false);
    void close_menu(u32 pi, bool tell_client);
    bool menu_still_valid(u32 pi);
    void close_menus_on(u32 kind, u32 data);
    bool chest_blocked(proto::BlockPos pos) const;  // ChestBlock.isChestBlockedAt: by a block, or a cat that sits on it
    void chest_opened(u32 chest, u32 by);           // (`by`: a row - a player's, or a copper golem's)
    void chest_closed(u32 chest, u32 by);
    u32 chest_users(proto::BlockPos pos, u32 chest);
    // ...of whom the copper golems: those that say they stand at one with its lid up (server/mobs/mob_copper_golem.cpp).
    u32 golems_at_chest(proto::BlockPos pos);
    std::vector<entity::Handle> chest_golems_;
    void lid_moved(u32 chest, bool open, u32 by);
    void trapped_chest_count_changed(proto::BlockPos pos);
    void block_event(i32 x, i32 y, i32 z, u8 b0, u8 b1, u32 of = kNone);  // `of`: the block it is for, if not the one there
    void run_block_events();
    void tick_furnaces();
    // ---- conduits (server/blocks/conduits.cpp)
    u32 new_conduit(proto::BlockPos pos);
    void tick_conduits();
    u32 conduit_frame(const Conduit& c) const;
    void conduit_effects(const Conduit& c, u32 frame);
    void conduit_hunt(Conduit& c, bool may_hunt);
    void show_conduit(u32 data);
    void drop_contents(proto::BlockPos pos, ItemStack* items, u32 n);
    // A chest that names a loot table (RandomizableContainer): is it still to be filled, the
    // filling - once, before whatever looks into it or spills it - and what a spectator is told
    // instead of being shown it.
    bool has_loot_table(u32 chest) const;
    void forget_loot_table(Chest& c, const nbt::Doc& doc);
    // False: its table makes a map, and where the map leads is still being found - the chest is
    // filled when that is known (`spilling`: and what it holds then falls out where it stood).
    // `slots`: how many of its stacks the container has (Game::container_size) - 0: as the block that stands there says.
    // `by`: the player that opens it or breaks it, whose the maps are that the table makes (MapThrottle); kNone: nobody.
    // `finder`: the player of "unpackLootTable(player)", who has found it (CriteriaTriggers.GENERATE_LOOT) - kNone where vanilla
    // hands it null, which is wherever nobody opens it.
    bool unpack_loot(u32 chest, bool spilling = false, u32 slots = 0, u32 by = kNone, u32 finder = kNone);
    void loot_will_spill(u32 pi, proto::BlockPos pos);
    void begin_waiting_loot();
    Used cannot_watch(u32 pi);
    u16 biome_at(i32 x, i32 y, i32 z) const;  // LevelReader.getBiome, as worldgen/biome's id
    // The one biome of a dimension that no climate makes (FixedBiomeSource).
    u16 own_biome() const { return static_cast<u16>(made_by_world_ ? info_.biome : dim_.biome); }
    // ---- maps (server/items/maps.cpp)
    // A container's filling that waits for where its maps lead: ExplorationMapFunction's searches,
    // one after the other on a worker, and then LootTable.fill with what they found.
    struct MapWorkList {
        MapWorkList();
        ~MapWorkList();
        std::vector<std::unique_ptr<MapWork>> list;
    };
    MapWork* find_map_work(proto::BlockPos pos);
    MapWork* begin_map_work(proto::BlockPos pos, std::string_view table, i64 seed, std::vector<u32>&& rows);
    void begin_merchant_map(entity::Handle merchant, proto::BlockPos at, u32 row);  // ...the one map of an offer (merchants.cpp)
    void end_merchant_map(entity::Handle merchant);
    ItemStack found_map(const ItemStack& stack, u32 row, const i32 at[3], std::span<const u8> watery);
    ItemStack found_map(const ItemStack& stack, u32 decoration, i32 zoom, const i32 at[3], std::span<const u8> watery);
    static ItemStack map_of(const ItemStack& stack, u32 id, u32 decoration, const i32 at[3]);  // ...the stack of a map there is
    void claim_starts(const worldgen::Search& search);  // StructureManager.addReference: what a map leads to is found once
    void known_starts(worldgen::Search& search);        // ...and those that were, for a search that passes them over
    static bool same_loot(const MapWork& work, std::string_view table, i64 seed);
    static bool map_work_done(const MapWork& work);
    static void spill_map_work(MapWork& work);
    void erase_map_work(MapWork* work);
    void locate_for_map(MapWork& work);
    void queue_map_search(MapWork& work,
                          worldgen::Search&& search);  // (server/commands/locate.cpp: it joins the commands' queue)
    bool forget_map_searches(MapWork& work);
    void map_located(MapWork& work, worldgen::Search& search);
    void wait_for_loot(proto::BlockPos pos, u32 pi, u32 hand, u32 face);
    void open_waited(proto::BlockPos pos, Uuid who, u32 hand, u32 face);
    // LootTable.fill of the table by its name into a container's slots at `pos`, by the seed or the
    // world's sequence. `work`: where the table's maps lead. `dry`: nothing is filled or drawn for
    // good - the maps the table would make are listed (rows of gen::loot::kMaps, in its order).
    // `one`: LootTable.getRandomItems instead - what the table makes, unsplit and in its order, of which the first
    // stack is slots[0] (what a brush brings out).
    void fill_loot(std::string_view name, i64 seed, const loot::Params& given, ItemStack* slots, MapWork* work,
                   std::vector<u32>* dry, u32 size = Chest::kSlots, bool one = false);
    ItemStack loot_map(const ItemStack& stack, u32 row, u32 answer, MapWork& work);
    i32 map_id_of(const ItemStack& stack) const;
    Used use_empty_map(u32 pi, u32 hand);
    // What a cartography table's menu asks (MenuWorld): of a map, and to make the map a result was marked to be.
    bool map_facts(const ItemStack& stack, u8& scale, bool& locked) const;
    bool makes_map(const ItemStack& stack) const;
    void map_crafted(ItemStack& stack, bool refused = false);
    static bool menu_map_facts(void* game, const ItemStack& map, u8& scale, bool& locked);
    static void menu_crafted(void* game, ItemStack& stack);
    MenuWorld menu_world_{{this, &Game::menu_map_facts}, &Game::menu_crafted, 0, &Game::menu_may_make};
    u32 new_map(i32 x, i32 z, u32 scale);
    void load_maps();
    void save_maps();
    u32 row_of(MapData::Holder& h) const;
    MapData::Holder* hold_map(u32 pi, u32 slot, u32 id);
    i8 map_rotation(double yrot) const;
    bool is_removed(u32 pi);
    void carry_map(u32 pi, MapData::Holder& own, const ItemStack& stack, u32 id, bool hides);
    void bring_marks(MapData& map, const ItemStack& stack);
    // ...marked with a banner it is used on (MapItem.useOn), for as long as that stands there.
    Used use_map(const ItemStack& held, proto::BlockPos pos);
    bool banner_at(proto::BlockPos pos, MapData::Banner& out) const;
    bool banner_stands(MapData::Banner& banner) const;
    void draw_map(u32 pi, MapData& map, MapData::Holder& holder);
    void send_map(u32 pi, u32 id, MapData& map, MapData::Holder& holder);
    void tick_maps(u32 pi);
    void leave_maps(u32 pi, bool crossing = false);
    void tend_map(u32 id);
    void tend_copies();
    bool drop_stale_holders(u32 id);
    void tend_watched();
    bool hides_from_maps(u32 pi) const;
    // The maps that hang in frames here (server/items/map_frames.cpp): each once, however many frames it is in.
    struct FramedMap {
        u32 map = 0;
        std::vector<u32> frames;  // by their slots
        std::vector<u64> told;    // whoever has all of it and is told what changes, a bit for each seat
        std::vector<u64> waits;   // ...and who stands in line for all of it (framed_line_)
        std::vector<u8> whole;    // all of it, as the last who asked were told it; empty: it has changed since
        bool asked = false;       // ...since its last turn
    };
    static i32 framed_map_of(const ItemStack& stack);
    void mark_frame(MapData& map, Hung& h, u32 dir);
    void unmark_frame(MapData& map, u32 slot);
    void frame_takes(u32 slot);
    void frame_lets_go(u32 slot, bool taken);
    bool sees_framed(u32 pi, const FramedMap& f) const;
    void ask_framed(u32 seat, u32 id);
    void forget_framed(u32 seat);
    void tell_framed(u32 pi, FramedMap& f);
    void tend_framed();
    usize turn_framed(FramedMap& f);
    std::vector<FramedMap> framed_;
    FramedLine framed_line_;  // who is still to be told all of which map
    i64 framed_room_ = 0;     // how many bytes of what changed may be told of now; less than none: as many too many were
    // `but`: a player who is not sent it - the one whose client makes the sound itself (Level.playSound(player, ...)).
    void play_sound(u32 sound, u32 source, double x, double y, double z, float volume, float pitch, u32 but = kNone);
    void play_sound(const item::Sound& sound, u32 whose, u32 source, double x, double y, double z, float volume, float pitch,
                    u32 but = kNone);
    // A sound that is sent by its name, of so many letters: is that paid for, for as many as are within `range`?
    bool pay_long_name(u32 purse, usize letters, double x, double y, double z, double range);
    float random_float() { return static_cast<float>(random() >> 40) * (1.0f / 16777216.0f); }           // RandomSource.nextFloat
    double random_double() { return static_cast<double>(random() >> 11) * (1.0 / 9007199254740992.0); }  // nextDouble
    u32 random_int(u32 bound) { return static_cast<u32>((random() >> 32) * bound >> 32); }               // nextInt(bound)
    // Registry.getRandom of one that data packs add to (reg::cow_sound_variant::kRegistry): an entry that there is.
    u32 random_entry(u32 registry) {
        const proto::reg::Registry& all = proto::reg::registries[registry];
        return proto::reg::drawn(all, random_int(proto::reg::to_draw(all)));
    }
    // Mth.randomBetweenInclusive(random, least, most), which is UniformInt.sample: "nextInt(most - least + 1) + least".
    i32 random_between(i32 least, i32 most) { return static_cast<i32>(random_int(static_cast<u32>(most - least + 1))) + least; }

    // ---- TNT and explosions (server/entities/explosion.cpp)
    bool prime_tnt(proto::BlockPos pos, i32 fuse, bool sound, u32 by = kNone, u32 event = events::kPrimeFuse);
    void tick_tnt(u32 slot, u32 row);
    // What kind of explosion: TNT's unless it says otherwise (ExplosionDamageCalculator and the
    // ExplosionInteraction of Level.explode).
    struct Blast {
        float knockback = 1.0f;       // getKnockbackMultiplier
        bool damages = true;          // shouldDamageEntity
        bool breaks = true;           // the blocks in reach go - else it is a burst of wind: they are triggered
                                      // (Game::explosion_hit), and reach is SimpleExplosionDamageCalculator's
        bool flying_unmoved = false;  // SimpleExplosionDamageCalculator: who flies is not thrown
        bool block_particles = true;  // Level.DEFAULT_EXPLOSION_BLOCK_PARTICLES in the packet
        // Its cloud, by how large it is, and how it sounds; none of any, unless it is said (cb::Explode::kNothing).
        u32 small_particle = proto::cb::Explode::kNothing, large_particle = proto::cb::Explode::kNothing,
            sound = proto::cb::Explode::kNothing;
        u32 damage_type = kNone;     // the damage type it hurts with, where that is not `explosion`
        bool spares_blocks = false;  // its calculator gives its own place a resistance no ray gets past: no block goes
        bool fire = false;           // Explosion.fire: it leaves fire behind, on a third of what it reached
        // What blows up lives, and is its own cause (Explosion.getIndirectSourceEntity of a LivingEntity: itself): the
        // damage is a player_explosion, by it (DamageSources.explosion(direct, causing)) - a creeper's, a wither's.
        bool by_source = false;
        u32 cause = kNone;  // ...or somebody else is behind it, by slot (an end crystal's: who destroyed it)
        // Level.ExplosionInteraction.NONE: what it would have taken of the blocks is worked out and told, and left where it is.
        bool keeps_blocks = false;
        bool from_centre = false;   // its damage comes from the centre (DamageSources.badRespawnPointExplosion(boomPos))
        bool spares_rails = false;  // a cart of TNT that was primed: a rail stays, and what is under it (BlastRule::kSparesRails)
        bool spares_portals = false;  // what came through a portal just now: that stays (BlastRule::kSparesPortals)
        bool blue_skull = false;      // a wither's blue skull: hardly a block resists it (BlastRule::kBlueSkull)
        // Level.ExplosionInteraction, of one that breaks blocks: which rule says whether what they drop decays - and a mob's
        // breaks none where mob_griefing is off. (NONE is `keeps_blocks`, TRIGGER is not `breaks`.)
        enum Interaction : u8 { kTnt, kBlock, kMob };
        Interaction interaction = kTnt;
        // What one came to: the points that its rays looked at, the places they reached, the blocks it broke, the stacks that
        // were asked to take what those dropped, the lines of sight to whom it reached, by their length in blocks, and what it
        // told how many (in bytes, each).
        struct Walked {
            u64 points = 0, sight = 0, asked = 0;
            usize bytes = 0;
            u32 reached = 0, broken = 0, told = 0;
        };
        // ---- of what a data pack's enchantment sets off (ExplodeEffect)
        // SimpleExplosionDamageCalculator, of it: no ray gets past what is in `immune`, a bit a block, and nothing else resists
        // - without a set every block resists as it does.
        bool of_a_pack = false;
        const std::vector<u64>* immune = nullptr;
        const DamageSource* hurts_as = nullptr;                // whose damage it is, whole
        std::span<const u8> small_made = {}, large_made = {};  // its particles with their options, in place of the numbers above
        std::span<const proto::cb::ExplosionParticle> rises = {};  // what comes of the blocks, in place of the two of all others
        Walked* walked = nullptr;                                  // told what it came to, for who pays for it
    };
    static Blast tnt_blast();
    static Blast wind_blast(float knockback, u32 sound);  // a burst of wind (server/entities/wind_charges.cpp)
    void explode(double x, double y, double z, float radius, u32 source = kNone, const Blast* how = nullptr);
    float seen_percent(double cx, double cy, double cz, const world::Aabb& box) const;

    // ---- blocks (server/blocks/block_actions.cpp)
    void on_player_action(u32 pi, const proto::sb::PlayerAction& a);
    void on_use_item_on(u32 pi, const proto::sb::UseItemOn& u);
    void build_limit_message(u32 pi, bool too_high);
    void on_use_item(u32 pi, const proto::sb::UseItem& u);
    void on_pick_block(u32 pi, const proto::sb::PickItemFromBlock& pk);
    void on_pick_entity(u32 pi, const proto::sb::PickItemFromEntity& pk);
    void pick_item(u32 pi, const ItemStack& stack);
    // ServerGamePacketListenerImpl.hasClientLoaded: it said so, or a while has passed - and it is
    // not dead, waiting to come back.
    bool client_loaded(const Player& p) const { return !p.dead && tick_ >= p.loaded_at_tick; }
    // The row of what a packet of player `pi` names (Level.getEntityOrPart). A number is an entity's of one dimension
    // here, where vanilla's are the server's: until a client has said that its player stands in this one, it names
    // what it saw in the one before - nothing that is here.
    u32 named_by(u32 pi, i32 id) const { return UNLIKELY(players_[pi].changing_dimension) ? entity::kNone : ents_.by_net_id(id); }
    bool crouching(const Player& p) const { return p.shift && !p.flying; }
    bool within_reach(u32 pi, proto::BlockPos pos, double buffer = 1.0) const;
    static u32 horizontal_direction(float yaw);
    // BlockPlaceContext, of whoever places a block: a player - or nobody (kNone), of whom a dispenser says how it is turned and
    // what it places (DirectionalPlaceContext; dispense_block). getHorizontalDirection, getRotation, isSecondaryUseActive,
    // getItemInHand.
    struct NobodyPlaces {
        u32 direction = 0;
        const ItemStack* stack = nullptr;
        bool over = false;  // the dispensers' purse was empty, or what the stack says is nothing that can be done here
    } nobody_places_;
    u32 placer_looks(u32 pi) const {
        if (LIKELY(pi != kNone)) return horizontal_direction(ents_.yaw[pi]);
        return nobody_places_.direction < world::kNorth ? u32{world::kNorth} : nobody_places_.direction;
    }
    float placer_turn(u32 pi) const;
    bool placer_sneaks(u32 pi) const { return pi != kNone && players_[pi].shift; }
    const ItemStack& placer_holds(u32 pi, u32 hand) const;
    Dispensed dispense_block(proto::BlockPos pos, u32 facing, ItemStack& stack);  // PlaceBlockDispenseBehavior
    // ---- mining (server/blocks/mining.cpp)
    bool has_correct_tool(u32 pi, world::BlockState state) const;
    float destroy_progress(u32 pi, world::BlockState state);
    void destroy_block_progress(u32 row, proto::BlockPos pos, i32 progress);
    void handle_block_break_action(u32 pi, const proto::sb::PlayerAction& a);
    void abort_destroy_block(u32 pi, proto::BlockPos pos);
    float increment_destroy_progress(u32 pi, world::BlockState state, proto::BlockPos pos, i32 ticks);
    void tick_mining();
    void destroy_and_ack(u32 pi, proto::BlockPos pos);
    bool destroy_block(u32 pi, proto::BlockPos pos);
    world::BlockState player_will_destroy(u32 pi, proto::BlockPos pos, world::BlockState state);
    void mine_block(u32 pi, world::BlockState state);
    void hurt_and_break(u32 pi, u32 hand, i32 amount);
    void wear_stack(ItemStack& stack, i32 amount, u32 whose = kNone);
    const ItemStack& equipment(u32 row, u32 slot) const;
    void wear(u32 row, u32 slot, i32 amount);
    void wear_to(u32 row, u32 slot, i32 now);
    void item_broke(u32 row, u32 slot, u32 item);
    void set_damage(u32 row, u32 slot, i32 value);
    void show_worn();
    void player_destroy(u32 pi, proto::BlockPos pos, world::BlockState state, const ItemStack& tool);
    bool place_block(u32 pi, const proto::sb::UseItemOn& u, const ItemStack& held, bool from_use = false);
    world::BlockState state_for_placement(u32 pi, const proto::sb::UseItemOn& u, const world::BlockInfo& block, u32 kind,
                                          proto::BlockPos at, bool replacing_clicked) const;
    void nearest_looking_directions(u32 pi, u32 out[6]) const;
    void placement_directions(u32 pi, u32 face, bool replacing_clicked, u32 out[6]) const;
    void entities_in(const world::Aabb& box, std::vector<u32>& rows, bool spectators = false) const;
    // (`looked`: how many were looked at for that is added to it.)
    bool anybody_in(std::span<const world::Box> boxes, const double origin[3], u32* looked = nullptr) const;
    bool obstructed(world::BlockState s, proto::BlockPos pos) const;
    world::BlockState state_for_client(proto::BlockPos pos) const;
    void ack(u32 pi, i32 sequence) { ack_[pi] = std::max(ack_[pi], sequence); }
    // Fill viewers_ with the players that have been sent chunk (cx, cz), and - if asked - border_
    // with those of them who have it on the edge of what they have been sent.
    void find_viewers(i32 cx, i32 cz, bool want_border);
    void broadcast_changes();

    // This tick's outbound bytes of a player (plaintext until flush). Always there while the
    // player is: the entity tracker writes to all of them without asking.
    base::ByteBuf& out(u32 pi) { return *out_[pi]; }
    template <class P>
    void send(u32 pi, const P& pkt) {
        proto::write_packet(out(pi), players_[pi].threshold, pkt);
    }
    // Serialize once, memcpy to every player of this game (all connections share one compression
    // threshold): PlayerList.broadcastAll(packet, dimension), and what every game says to its own.
    template <class P>
    void broadcast(const P& pkt, u32 except = kNone) {
        scratch_.clear();
        proto::write_packet(scratch_, s_.compression_threshold, pkt);
        for (u32 i = 0; i < players_.size(); ++i)
            if (i != except) out(i).append(scratch_.data, scratch_.len);
    }
    // PlayerList.broadcastAll(packet): to every player of the server - this game's now, the other
    // games' when the hub has passed the same bytes on (server/everyone.hpp).
    template <class P>
    void broadcast_all(const P& pkt) {
        broadcast(pkt);
        tell_everyone(Tell::kEveryone);
    }
    // ---- what everyone hears (server/everyone.hpp)
    void tell_everyone(Tell::Audience audience);  // the framed packet in scratch_, to the other games' players
    // ...or `what` - a frame, or the tail of a chat message -, to those of them that are of the team, or are not (TeamTell).
    void tell_team(Tell::Audience audience, std::string_view team, const Uuid& but, std::span<const u8> what);
    void hear_tell(std::span<const u8> record);
    void hear_chat(std::span<const u8> record);
    void hear_roster(std::span<const u8> record);
    void report_roster(u32 pi, RosterWord::What what);
    void tell_latencies();
    void hear_clocks(std::span<const u8> record);
    void sync_clocks();
    void await_start();

    const Settings& s_;
    // What the options leave out (server/options.hpp), for what asks it by the tick, the packet or the entity: flags that lie
    // together. Whatever is asked seldom asks s_.options.
    struct Has {
        bool statistics, advancements, recipe_book, hunger, think, push, fluids;
        explicit Has(const Options& o)
            : statistics(o.players.statistics),
              advancements(o.players.advancements),
              recipe_book(o.players.recipe_book),
              hunger(o.players.hunger),
              think(o.mobs.think),
              push(o.entities.push),
              fluids(o.world.fluids) {}
    };
    const Has has_;
    const i64 item_life_;                          // ItemEntity.LIFETIME: the age at which an item is discarded, in ticks...
    const i32 arrow_life_, orb_life_;              // ...an arrow, by how long it has been in the ground; ExperienceOrb.LIFETIME
    const i32 awake_chunks_;                       // mobs.awake_within in chunks, a part of one for a whole; 0: everywhere
    GameType default_mode_ = GameType::kCreative;  // MinecraftServer.getDefaultGameType: `gamemode`, /defaultgamemode
    i32 idle_timeout_ = 0;                         // DedicatedServer.playerIdleTimeout: `player-idle-timeout`, /setidletimeout
    u64 tick_ms_ = 0;                              // Util.getMillis() as this tick began (what idleness is counted in)
    Difficulty difficulty_ = Difficulty::kNormal;  // LevelData.getDifficulty: `difficulty`, /difficulty
    bool natural_regeneration_ = true;             // the game rule natural_health_regeneration: the setting, /gamerule
    bool pvp_ = true;                              // the game rule pvp (ServerLevel.isPvpAllowed): the setting, /gamerule
    // The game rule players_sleeping_percentage - the setting, /gamerule - and ServerLevel.sleepStatus.
    i32 sleeping_percentage_ = 100;
    i32 random_tick_speed_ = 3;  // the game rule random_tick_speed: the setting, until a command says otherwise
    // The game rule fire_spread_radius_around_player: how near a player must be for a fire to burn on and for
    // lava to light one - -1: everywhere, 0: nowhere (/gamerule).
    i32 fire_spread_radius_ = 128;
    // The game rule max_snow_accumulation_height: how many layers of snow a snowfall lays, 0: none (/gamerule).
    i32 max_snow_height_ = 1;
    bool advance_weather_ = true;  // the game rule advance_weather: the setting, /gamerule
    // The game rules of commands and of the blocks that run them or spawn (/gamerule, kept by the world):
    // command_blocks_work, command_block_output, send_command_feedback, log_admin_commands, spawner_blocks_work,
    // max_command_sequence_length.
    bool command_blocks_work_ = true, command_block_output_ = true, send_command_feedback_ = true, log_admin_commands_ = true;
    bool spawner_blocks_work_ = true;
    bool spawn_wardens_ = true;
    // The game rules mobs go by, each by its name (server/game_rules.hpp; /gamerule, kept by the world).
    bool mob_griefing_ = true;
    bool universal_anger_ = false, forgive_dead_players_ = true;
    i32 max_entity_cramming_ = 24;  // 0: any number
    bool mob_drops_ = true, block_drops_ = true, entity_drops_ = true;
    bool block_explosion_drop_decay_ = true, mob_explosion_drop_decay_ = true, tnt_explosion_drop_decay_ = false;
    bool tnt_explodes_ = true, projectiles_can_break_blocks_ = true;
    bool show_death_messages_ = true;
    bool spawn_patrols_ = true, spawn_phantoms_ = true, spawn_wandering_traders_ = true;
    bool show_advancement_messages_ = true;
    bool locator_bar_ = true;  // (Game::Locator)
    // ...and player_movement_check, elytra_movement_check: is a player put back that moved too quickly (moved_too_quickly)?
    bool player_movement_check_ = true, elytra_movement_check_ = true;
    i32 max_command_sequence_length_ = 65536;
    i32 max_command_forks_ = 65536;        // how many sources one line may come to (Commands.executeCommandInContext)
    i32 max_block_modifications_ = 32768;  // how many blocks one line may change (/fill, /clone, /fillbiome)
    bool advance_time_ = true;             // do the world's clocks run (tick_clocks)? The setting, /gamerule
    bool water_source_conversion_ = true, lava_source_conversion_ = false;  // (fluid_rules; settings as well)
    bool spread_vines_ = true;
    // What hurts a player (hurt_living), and what one that dies leaves and comes back with (player_dies, respawn).
    bool drowning_damage_ = true, fall_damage_ = true, fire_damage_ = true, freeze_damage_ = true;
    bool keep_inventory_ = false, immediate_respawn_ = false, pearls_vanish_ = true;
    i32 respawn_radius_ = 10;                 // how far about the world's spawn who appears there does (find_spawn_place)
    bool reduced_debug_info_ = false;         // what a client's debug screen leaves out: the client's to do
    bool global_sound_events_ = true;         // is the wither, the dragon, the end's portal heard all over (global_level_event)?
    bool spectators_generate_chunks_ = true;  // are chunks loaded for who watches (asks_for_chunks)?
    bool enters_nether_ = true;               // allow_entering_nether_using_portals
    i32 portal_delay_ = 80, portal_delay_creative_ = 0;  // players_nether_portal_default_delay, .._creative_delay: ticks
    // Who is on whose locator bar (server/locator.hpp); and by entity slot its column there + 1, 0: it is on nobody's.
    Waypoints waypoints_;
    std::vector<u32> waypoint_of_;
    sleep::Status sleep_;
    // The boots of mobs that wore as they were put on, as they are since (Mover::kBootsAsLeft): those are no other pair.
    std::vector<std::pair<entity::Handle, ItemStack>> boots_left_;
    std::vector<entity::Handle> worn_pending_;  // whose equipment changed since their last tick (show_worn)
    // What a spear reaches (entities_along): kept, so that a spear held out costs no allocation a tick.
    std::vector<Touched> stab_hits_;
    std::vector<entity::Handle> stab_near_;
    std::vector<u32> crystal_rows_;  // (crystals_in, of a spear, a piston and a lid)
    std::vector<std::unique_ptr<net::Reactor>>& reactors_;
    base::Workers& workers_;
    const WorldInfo& info_;                                       // what the server was started with: nothing of it changes
    const i64 zoom_seed_ = worldgen::obfuscate_seed(info_.seed);  // BiomeManager.biomeZoomSeed: a SHA-256, made once
    // What the server has one of and this game writes in the tick it needs it: the random sequences,
    // the maps' numbers and where they led (server/shared.hpp: held while it is read or written).
    Shared& shared_;
    // What the data packs hold, as this game has it: never null, and another after a reload (docs/conventions/data-packs.md).
    std::shared_ptr<const packs::Library> library_ = std::make_shared<const packs::Library>();
    std::unique_ptr<Packs> packs_;
    bool functions_tick_ = false;  // there is something for Packs::tick to run in the next tick
    // Who pays for what a line, a text or a draw asks of the packs' and the jar's conditions, numbers and tables: the line that a
    // run is at (Run::Purse), a line outside of one (Tables::Line), a draw (Tables::Asked). Null while nothing asks.
    LootWork* loot_work_ = nullptr;
    // Which dimension this game is: its row of the table, and its index there.
    const DimensionRow& dim_;
    const proto::gen::dimension::Type& dim_type_;  // type_of(dim_): what a tick asks of its own dimension's
    u32 dimension_;
    bool has_weather_;  // Level.canHaveWeather: of the server's dimensions the overworld, or what a data pack makes of them
    // Which dimensions the server runs, this one among them: whoever means another asks first (elaine.json: dimensions.*).
    const DimensionSet there_;
    // How many of them can have weather, and how often this game advances the one there is in a tick: once for each of them, of
    // the game that does (weather_owner), and never in the others.
    const u8 weathers_, weather_steps_;
    // ---- this game among the server's owners (docs/conventions/dimensions.md)
    Mail::Box& box_;
    u32 owner_;              // which it is: its dimension's index + 1 (its port of every reactor, its buffers' tag)
    FloorEnd floor_;         // what it has of the floor: whom it has stand still for it, and for whom it does (server/floor.hpp)
    u32 begun_ = 0;          // the last loop the hub told it to begin (Mail::Box::begun)
    bool led_ = false;       // this loop was begun by the hub: only what was mailed before it is read
    bool paused_ = false;    // nobody is on, and nothing ticks (MailKind::kPause): it is led, and rarely
    bool save_all_ = false;  // ...and all that is loaded is to be written, now (tend_chunks)
    bool hub_stop_ = false;  // the hub has said that the server stops (MailKind::kStop)
    bool hub_last_ = false;  // ...and that nothing more comes (MailKind::kLast)
    bool respawn_waits_ = false;  // some player's respawn_waiting may be set: looked at among the next loop's packets
    Routed routed_;               // the connections that are this game's and whose players are on their way
    std::vector<std::unique_ptr<Traveller>> arrivals_;  // who came by this loop's mail, until they are made players
    std::vector<HubKick> hub_kicks_;
    // What everyone hears, counted as the hub counts it (Hub::Counts): the records of kTell, kChat and kSet this
    // game has read from the hub, and those it has mailed it. A player that is sent on takes both along as they
    // were when it left: the hub knows by them what it heard here and what it did not (Hub::on_travel).
    u32 heard_ = 0, said_ = 0;
    // The last of what this game said, as it mailed them, each by its count: who arrives from another dimension is said those the
    // hub had not read when it handed the player on (Traveller::hub_read) - this game told its own players then, and nobody else
    // told that one.
    SaidLog<HubWord> said_log_;
    std::vector<HubWord> for_one_;  // MailKind::kFor, of this loop's mail: said when those who arrived are players
    // ...and what everyone hears, read behind an arrival of this loop's mail, or said here since: in the order it came, for as
    // long as somebody waits for its place (Traveller::owed_from).
    std::vector<HubWord> owed_;
    // Entities that left for another dimension in this loop, by the owner they go to (mail_crossers), and
    // those that came and whose place is not known yet (place_crossers).
    std::unique_ptr<Crossers> crossing_[kMostOwners];
    u32 crossing_to_ = 0;  // ...a bit for each of those there are
    Crossers* crossers_to(u32 dimension, u8 version);
    struct CameAcross {
        Crossers::One one;
        u8 version = 0;
    };
    std::vector<CameAcross> came_across_;
    base::ByteBuf cross_scratch_;
    // What stands in a portal or waits for one's cooldown (handle_portals), and what a portal moves within this
    // dimension, until its place is there (place_locals). Where in that list an entity is, by its slot (kNone: nowhere) -
    // which is in_portal()'s to ask: one that is gone leaves its place there until the list is next walked - and how many
    // of the list are players (whose slots are their seats).
    std::vector<InPortal> in_portal_;
    std::vector<u32> portal_at_;
    u32 portal_players_ = 0;
    struct Local {
        entity::Handle who = 0;
        Arrival arrival;
    };
    std::vector<Local> locals_;
    // The nether portal's blocks, by chunk (portal_block_changed): x | z << 4 | (y - the lowest) << 8. Read once
    // an arrival, changed once a portal: no table of a tick's.
    std::unordered_map<u64, std::vector<u32>> portal_blocks_;
    bool portals_unsaved_ = false;
    std::vector<Ticket> tickets_;
    ForcedChunks forced_;
    Saves saves_;
    bool autosave_ = true;  // not ServerLevel.noSave: chunks are written as their turns come, and leave (Setting::kAutosave)
    std::vector<Departure> departures_;   // who is marked to leave when this loop ends
    std::vector<Departed> departed_;      // who left, until the reactor has said that its connection is the other game's
    u32 sent_on_ = 0, sent_on_late_ = 0;  // so many since the start; and of so many it had not by the end of that loop
    // Per reactor: the records that were read at a loop's end, on the way to a Routed, and are other
    // connections' - a u32 length before each. The next drain runs them before the ring.
    std::vector<std::vector<u8>> carry_;
    // What this game has seen of the others' loops (Mail::Box::loops_of), and when it last saw each move.
    struct Seen {
        u32 loops = 0;
        u64 moved_ms = 0;
    };
    Seen seen_[kMostOwners];
    std::vector<cmd::ConsoleLine> console_lines_;  // the lines of the console and by RCON of this loop's mail, until they are run
    // How many settings this game has changed and told the hub, and how many changes of each game it has heard of (by owner, its
    // own among them): TestsWord::changed.
    u32 sets_said_ = 0;
    std::array<u32, kMostOwners> sets_heard_{};
    Unheard unheard_;  // the settings this game changed and the hub has not passed back yet
    Roster others_;    // the roster's rows of the players that are in other games
    // The teams as this game sees them (follow_teams), and who has joined or left one since they were counted. Whether any of
    // them holds its own or others off, whether any lets its own not be hurt: what a push and a hit ask first.
    TeamsSeen teams_;
    std::unordered_map<std::string, u16> teams_since_;
    u32 teams_seen_ = 0;  // how often anything of them was new: for whoever keeps what was made of them
    bool teams_hold_ = false, teams_spare_ = false;
    std::vector<u16> teams_had_;           // follow_teams': the numbers before
    u32 latencies_told_ = 0;               // PlayerList.sendAllPlayerInfoIn: so many ticks ago (tell_latencies)
    u64 keepalives_ns_ = 0;                // when keepalives() last looked
    u32 clock_changes_[kMostClocks] = {};  // how many changes of each clock the hub has passed on (ClockSync)
    WorldSpawn world_spawn_;               // the world's spawn: the hub's, and this is this game's copy
    SpawnMoved spawn_moved_;               // ...and where it is instead, while the world border leaves it out (tend_world_spawn)
    bool made_by_world_;                   // its chunks are made by the world's own generator (DimensionRow::kWorld)
    world::FlatGenerator flat_generator_;
    world::EmptyGenerator empty_generator_;
    std::unique_ptr<worldgen::NoiseGenerator> noise_generator_;  // this dimension's terrain, of a world that has it; or a data
                                                                 // pack's layers, where anything grows or stands on them
    std::unique_ptr<LiveFeatures, LiveFeaturesFree>
        live_features_;  // what a tree grows with, once one has (server/blocks/trees.cpp)
    world::ChunkGenerator& generator_;
    // FlatLevelSource's and DebugLevelSource's getMinY and getGenDepth are 0 and 384, whatever the dimension is; what is counted
    // from the bottom or the top of such a world goes by these (VerticalAnchor.Context.from: "Math.max(heightAccessor.getMinY(),
    // generator.getMinY())", "Math.min(heightAccessor.getHeight(), generator.getGenDepth())").
    bool of_no_noise() const { return generator_.is_flat() || dim_.generator == DimensionRow::kDebug; }
    i32 plain_min_y() const { return std::max(world_.min_y(), 0); }
    i32 plain_depth() const { return std::min(static_cast<i32>(world_.sections()) * 16, 384); }
    i32 sea_level_;  // generator_.sea_level(): Level.getSeaLevel of this dimension
    world::Dimension world_;
    world::poi::Index poi_;  // the dimension's points of interest, and its villages (docs/conventions/villages.md)

    // Every entity of the world; rows [0, players_.size()) are the players, in our order.
    entity::Store ents_;
    entity::Tracker tracker_;

    // hot (SoA), index = player index = entity index
    std::vector<i32> pcx_, pcz_, pview_;  // chunk the client's view is centred on, and its radius
    // ...and how far chunks are loaded for it: the same, or 0 - which no chunk is within (viewers.hpp) - where none are
    // (asks_for_chunks), or while it has no view.
    std::vector<i32> pload_;
    std::vector<i32> ack_;  // highest block-change sequence to acknowledge this tick, -1 = none
    // Chat, read for every recipient of every message: what this client has been sent of it (its count of player_chat
    // packets, the signatures it has by number: server/chat_session.hpp), and what it wants to be shown (ChatVisiblity).
    std::vector<chat::Listener> chat_to_;
    std::vector<u8> chat_visibility_;
    std::vector<u8> dirty_;  // k*Dirty bits: almost always 0, so a tick skips the inventories
    // (A bit each: two branches that take the same one for two things merge without a word.)
    static_assert(kMenuDirty + kEquipDirty + kAttrDirty + kAttrFresh + kLeaving + kViewBehind + kSwingOwed + kMenuTold ==
                  (kMenuDirty | kEquipDirty | kAttrDirty | kAttrFresh | kLeaving | kViewBehind | kSwingOwed | kMenuTold));
    std::vector<base::ByteBuf*> out_;  // this tick's output, never null
    // cold, same index
    std::vector<ChunkSender> senders_;
    std::vector<Player> players_;
    std::vector<std::vector<u32>> slot_to_player_;  // [reactor][slot] -> player index
    u32 autosave_at_ = 0;                           // autosave_players(): whose turn it is
    base::ByteBuf player_scratch_;
    Files files_;  // the maps' files (after everything its answers touch: it waits for them when it goes)

    base::BufPool pool_;
    base::ByteBuf scratch_;
    base::ByteBuf text_scratch_;                          // one text component, encoded, on its way into a packet
    base::ByteBuf chat_name_, chat_target_, chat_shown_;  // a chat message being encoded...
    chat::Relay chat_relay_;                              // ...and told
    std::vector<entity::Handle> put_out_;                 // who was told to go in this loop (let_go)
    std::vector<entity::Handle> unheard_from_;            // whose clients say nothing of what they are sent (kick_unheard)
    std::vector<u8> touched_;                             // per reactor: needs a wake after flush
    std::vector<u32> viewers_, border_;
    std::vector<entity::PendingChunks> pending_views_;  // what the tracker reads of senders_
    struct Nearest {                                    // send_chunks(): a pending chunk and how far it is
        i32 d2, x, z;
    };
    std::vector<Nearest> nearest_;
    // Chunk upkeep: what the walk over the chunks picked this tick, and the entities found in them.
    std::vector<world::Chunk*> leaving_, saving_;
    bool save_now_ = false;  // some chunk is to be written as this loop ends (Chunk::kSaveNow)
    struct EntityAt {
        u64 chunk;  // packed chunk position
        u32 slot;
    };
    std::vector<EntityAt> entities_at_;
    base::ByteBuf part_blocks_, part_entities_;
    // Block entities that are kept as the tag they came as: the tag's bytes, by index.
    std::vector<std::vector<u8>> opaque_;
    std::vector<u32> opaque_free_;
    std::vector<u16> update_pos_, update_state_;
    u64 tick_ = 0;  // MinecraftServer.tickCount: every tick, also one of a game that stands still
    // SpecialDates.isHalloween, as the clock said when the loop last looked (once a minute): what a zombie or a
    // skeleton is made with asks it, and is not to read the clock (server/mobs/equipment.cpp).
    bool halloween_ = false;
    // The passes over the entities there have been - one in every tick of a game that runs
    // (TickRateManager.runsNormally), none while it is frozen: what an entity's age is counted in.
    // During a pass it is the passes before this one.
    u64 entity_tick_ = 0;
    // `/tick`: the rate (the `tick-rate` setting until a command says otherwise), frozen, stepping,
    // sprinting. What is counted in seconds is counted in ticks of this rate (MinecraftServer's
    // autosave is).
    TickRate rate_;
    u64 ticks_of(u64 seconds) const { return std::max<u64>(1, static_cast<u64>(rate_.rate * static_cast<float>(seconds))); }
    // MinecraftServer.tickTimesNanos: how long each of the last hundred ticks took (`/tick query`).
    static constexpr u32 kTickSamples = 100;
    u64 tick_times_[kTickSamples] = {};
    u64 tick_times_sum_ = 0;
    u64 average_tick_ns() const { return tick_times_sum_ / std::min<u64>(kTickSamples, std::max<u64>(tick_, 1)); }
    u64 rng_;

    // Item entities: what an ItemEntity has beyond its row of the entity table (where its stack
    // is). Parallel arrays in no order, found from the entity's slot.
    std::vector<u32> item_slot_;  // the entity
    static constexpr i64 kItemNever = INT64_MAX;
    std::vector<u64> item_born_;      // (entity) tick it was created in: Entity.tickCount is tick - born + 1 as it ticks
    std::vector<i64> item_age_from_;  // tick ItemEntity.age counts from (a merge keeps the younger age); kItemNever: it has none
    // The entity tick from which a player can pick it up (after so many passes); kItemNever: none. Below nought it is a delay
    // that a tag said, which does not count: a player never can, and what asks whether there is any left finds none.
    std::vector<i64> item_pickup_;
    std::vector<u32> item_cell_;     // its position in its cell of item_grid_
    std::vector<u32> item_of_slot_;  // entity slot -> index into the arrays above, kNone
    // Where the items are, by 2 x 2 block cell and entity slot: what a player's reach or an
    // item's neighbourhood has to look at. The cell size is measured (bench "pickup scan", 500
    // players and 2000 items within 40 blocks of each other, per tick): 1.7 - 2.0 ms through the
    // tracker's 64-block cells, 0.5 ms with 8 blocks, 0.26 with 4, 0.18 with 2. Spread out it
    // is 8 - 10 us whatever the size.
    using ItemGrid = entity::BasicGrid<1>;
    static i32 item_cell_of(double v) { return ItemGrid::cell_of(proto::floor_int(v)); }
    ItemGrid item_grid_;
    std::vector<u32> item_scratch_;   // candidates of one spatial query, as entity slots
    std::vector<u32> item_dead_;      // entity slots to remove at the end of tick_items()
    std::vector<i16> item_health_;    // ItemEntity.health: 5, less what explosions took
    std::vector<Uuid> item_thrower_;  // ItemEntity.thrower: whose hand it was thrown out of; none: {}
    // Experience orbs: by entity slot, and where they are - by the same 2 x 2 block cells as the
    // items, in a grid of their own (an orb asks only for orbs, a player's touch for either).
    std::vector<Orb> orbs_;
    ItemGrid orb_grid_;
    std::vector<u32> orb_scratch_;  // candidates of one spatial query, as entity slots
    u32 orb_count_ = 0;             // how many there are
    // What flies: by entity slot, and the slots there are - what a plate, a button or a player's reach looks through.
    std::vector<Shot> shots_;
    std::vector<u32> shot_slots_;
    std::vector<u32> shot_scratch_;  // candidates of one of its looks along its way, as rows
    // The arrows that are in the ground, by the 2 x 2 block cells the items are kept by: what a player picks up.
    ItemGrid arrow_grid_;
    // All that flies, by 8 x 8 block cells: for a blast, which throws whatever of it is near (shots_near). Of few it looks at
    // each; where many fly the cells are made for the first blast that asks and kept - every shot that moves on, is made or goes
    // says so - until none has asked for two seconds: whoever shoots where nothing blows up pays one test a tick for each shot.
    // What it is for is `bench 'blast:'`: wind charges, of which a crowd of five hundred keeps 5 350 in the air and bursts fifty
    // a tick.
    using ShotCells = entity::BasicGrid<3>;
    ShotCells shot_cells_;
    static constexpr usize kManyShots = 256;
    static constexpr u64 kShotCellsKept = 40;
    bool shot_cells_kept_ = false;
    u32 ticking_shot_ = kNone;  // whose tick is under way
    u64 shots_asked_ = 0;       // the tick they were asked for last
    Effects effects_;           // what the menu operation being handled asks of the world

    // Block entities: what a chest (of wood or copper; a barrel too) and a furnace (a smoker, a
    // blast furnace) hold. A world::BlockEntityRef's `data` is the
    // index here; entries are reused (alive = false in between), never moved, so that the menus
    // open on them can name them by index. Furnaces are walked every tick: the ones that
    // neither burn nor could start to are skipped by one test (Furnace::idle).
    std::vector<Chest> chests_;
    std::vector<std::unique_ptr<MapData>> maps_;  // by MapId; null: the world has no map of that number
    // A map held where it is not drawn (server/items/maps.cpp): the copies this game keeps of other dimensions' maps, and
    // the maps of its own that somebody carries elsewhere, or is on the way there with (MapData::tended).
    std::vector<u32> copies_, watched_;
    // This game's own maps that have a holder - or had one that is gone: where a player leaves, these are looked
    // through and not every map there ever was (leave_maps).
    std::vector<u32> carried_maps_;
    MapThrottle crafter_maps_, chest_maps_;                      // the maps that crafters made of late, and loot tables
    std::deque<u32> loot_waits_;                                 // containers that are to be filled when those have room
    std::vector<proto::cb::MapItemData::Decoration> map_marks_;  // send_map: the marks being sent
    std::vector<u32> map_passed_;                                // draw_map: the banners that were passed
    bool copies_changed_ = false;
    u32 copies_wait_ = 0;  // bits of dimensions: whose game stands and is to be told who carries its maps when it ticks again
    bool maps_elsewhere_ = false;  // another game has a map: what this game's players carry is looked at
    bool maps_told_ = false;       // ...and the others were told that this one has
    MapWorkList map_work_;
    std::vector<Furnace> furnaces_;
    std::vector<u32> chest_free_, furnace_free_;
    std::vector<Sign> signs_;
    std::vector<u32> sign_free_;
    std::vector<Conduit> conduits_;  // walked every tick (tick_conduits): each looks around every fortieth
    std::vector<u32> conduit_free_;
    std::vector<Gadget> gadgets_;  // a comparator's output, a daylight detector: block entities that are a number, or nothing
    std::vector<u32> gadget_free_;
    // What pistons are moving: the entries, the free ones, and those that are under way in the order they were
    // made (kNone: ended in this pass) - which is the order they tick in.
    std::vector<MovingPiston> moving_;
    std::vector<u32> moving_free_, moving_order_;
    std::vector<u32> crafter_order_;  // the crafters, likewise (CrafterBlockEntity.serverTick)
    std::vector<u32> tickers_;        // ...and the jukeboxes, campfires and brewing stands (tick_tickers)
    usize ticker_at_ = 0;             // how far into tickers_ this tick has come
    bool ticker_holes_ = false;
    u32 chests_made_ = 0;            // Chest::made of the next one
    std::vector<u32> hopper_order_;  // the hoppers (entries of chests_) in the order they were made: the order they tick in
    std::vector<world::BlockState> piston_scratch_;
    std::vector<entity::Handle> piston_entities_;
    // PistonMovingBlockEntity.NOCLIP: the direction a piston is pushing an entity in just now (kNone: none is) -
    // the blocks that go that way are no obstacle to it.
    u32 piston_noclip_ = kNone;
    // The shulker boxes whose lids are moving (entries of chests_; kNone: one that went in this pass), in the
    // order they began to: the ones ShulkerBoxBlockEntity.tick has anything to do for.
    std::vector<u32> lids_;
    // Dust that was asked and had nothing to do (server/redstone/wire.cpp, "asked again"): where, as what, and at which count
    // of everything a signal is read from - a block that changed, a comparator's output - since the updates that run
    // began. A piece of dust that is asked again before that count moved has the same answer, and is not asked.
    struct WireMemo {
        proto::BlockPos pos{};
        u64 serial = 0;
        world::BlockState state = 0;
    };
    static constexpr u32 kWireMemos = 256;
    WireMemo wire_memo_[kWireMemos];
    u64 signal_serial_ = 1;
    // movedByPiston, of the onPlace that runs and of the neighborChanged that runs (a rail's are asked: one a piston
    // set down where nothing holds it goes without telling its neighbours).
    bool placing_moved_ = false;
    bool told_moved_ = false;
    bool handling_tick_ = false;                   // Level.isHandlingTick: from the scheduled ticks to the block events of a tick
    SignEditors sign_editors_;                     // the signs somebody may write on just now (tick_signs)
    const proto::sb::UseItemOn* using_ = nullptr;  // ...and the click itself, while its block is asked (Game::use_block)
    u32 last_use_face_ = 0;                        // the face of the block that is being clicked (BlockHitResult.getDirection)
    // ...and which of its two hooks took the click (Game::of_item): BlockState.useItemOn, else useWithoutItem. An advancement
    // asks for the one or the other (ServerPlayerGameMode.useItemOn).
    bool item_took_ = false;
    // ...and the stack it was done with, where another lies in that hand by now: used up (a bottle that is full now), or in a
    // shelf. Vanilla goes on asking the one it began with (CriteriaTriggers.ANY_BLOCK_USE). None: it is in the hand, whatever is
    // left of it.
    std::optional<ItemStack> put_out_of_hand_;
    std::vector<BlockEventData> block_events_;
    usize block_events_run_ = 0;                                // while they run: how many of them have been
    void clear_block_events(const i32 lo[3], const i32 hi[3]);  // ServerLevel.clearBlockEvents, of a box with both its ends
    // CollectingNeighborUpdater: the updates that wait (a stack), those the one that runs has
    // made, how many there have been since the first of this chain, and how many there may be.
    std::vector<NeighborUpdate> update_stack_, update_added_;
    u32 update_count_ = 0;
    // RedstoneWireBlock.shouldSignal: false while dust asks what the blocks around it give - then dust gives nothing.
    mutable bool wire_signals_ = true;
    // RedstoneTorchBlock.RECENT_TOGGLES: where a torch went out of late, and when - eight times in sixty ticks burn it out.
    struct TorchToggle {
        proto::BlockPos pos;
        u64 when;
    };
    std::vector<TorchToggle> torch_toggles_;
    u64 time_ = 0;  // Level.getGameTime: what scheduled ticks are due by
    // ServerClockManager: the world's clocks, and what is missing of the light of this dimension's
    // sky (Level.skyDarken, brought up to date once a tick: by the overworld's clock where the day runs).
    Clock clocks_[kMostClocks];  // clock_count() of them
    i32 sky_darken_ = 0;
    // What says what the attributes of a place are (packs::Environment; null: the jar's), what this dimension makes of it, and
    // that once more where a tick is to go by it (says).
    std::shared_ptr<const packs::Environment> environment_;
    std::unique_ptr<packs::Surroundings> surroundings_;
    packs::Surroundings* places_ = nullptr;
    std::vector<u32> timelines_beside_;  // run_timelines
    // WeatherData, and how far the sky has come towards it (Level.rainLevel, thunderLevel: a
    // hundredth a tick) - which is what a client is told and what "it rains" is asked of.
    Weather weather_;
    float rain_level_ = 0.0f, thunder_level_ = 0.0f;
    // ServerCommandSuggestionsProvider: the line each of these players last asked about - one
    // answer a tick, to the latest question.
    struct SuggestionRequest {
        u64 player;  // entity::Handle
        u32 id;
        std::string line;
    };
    std::vector<SuggestionRequest> suggestion_requests_;
    u32 random_value_ = 0;  // Level.randValue: where the random ticks fall
    // A random tick that is run only to be seen doing nothing (world::kCheckDormantSections).
    bool expect_no_change_ = false;
    std::vector<world::Chunk*> random_scratch_;
    std::vector<Falling> falling_;    // by entity slot
    std::vector<u32> falling_slots_;  // the falling blocks there are: what a block being placed, or an explosion, looks through
    // Menu titles, as the text components vanilla sends (text::transcode), and update_recipes.
    std::vector<u8> title_stations_[kStationCount];
    std::vector<u8> title_chest_, title_double_chest_, title_furnace_, title_crafting_, title_anvil_, title_barrel_,
        title_smoker_, title_blast_furnace_, title_hopper_, title_dropper_, title_dispenser_, title_crafter_, title_shulker_box_,
        title_ender_chest_, title_brewing_, title_lectern_, title_beacon_, title_enchanting_;
    base::ByteBuf recipes_frame_;

    // Primed TNT, by slot: what an explosion looks through for others to push.
    std::vector<u32> tnt_;
    entity::BySlot<entity::Ref> tnt_lit_;  // PrimedTnt.owner: who lit it, of one that somebody did
    u32 tnt_owner(u32 slot);               // getOwner: that one's row, if it lives and is here

    // Everything that ticks, in the order it was created (EntityTickList): entity slots, kNone
    // where one was removed. movers_ is by entity slot.
    std::vector<u32> tick_order_;
    u32 tick_holes_ = 0;
    bool entities_ticked_ = false;        // the pass over them is under way: what is created now has its first tick in the next
    u32 ticked_ = 0;                      // ...in which so many places of the list have had their turn, or have it (tick_count)
    u32 asleep_ = 0, asleep_living_ = 0;  // how many of them are at rest; how many of those are alive
    struct Dozing {
        u32 slot, looked;  // ...and the last pass that it had a tick in, or was looked at (passes_begun)
    };
    std::vector<Dozing> dozing_;  // those that doze (Mover::dozes: where in it)
    u32 doze_turn_ = 0;           // whose turn it is of them (tend_dozing)
    std::vector<Mover> movers_;
    std::vector<ItemSleep> item_sleep_;
    phys::Scratch phys_scratch_;
    // Where the living and the players are, by 4 x 4 block cell and entity slot: who may be
    // touching whom (LivingEntity.pushEntities, an explosion). A query reaches as far as the
    // widest of them is wide: of those there are now (enter_push_grid, left_grid).
    using PushGrid = entity::BasicGrid<2>;
    static i32 push_cell_of(double v) { return PushGrid::cell_of(proto::floor_int(v)); }
    PushGrid push_grid_;
    float push_half_width_ = 0.3f;
    std::vector<u32> wide_;  // (the slots of those that are wider than their type ever is by itself: Game::grew_wider)
    // ...and where what nothing moves is - a mannequin, a painting: what was put somewhere and stays (kMoverNone, but
    // items of nothing) - by the same cells: what flies may hit one. Its place is kept where a mover's is (Mover::cell).
    PushGrid still_grid_;
    float still_half_width_ = 0.0f;
    // ...and what flies and can itself be hit (target_kind), by the same cells: every shot, every arrow and every spear that is
    // held out asks for it each tick (targets_in), with one test where there is none. By count, not measured: five hundred who
    // throw wind charges as fast as they may (one in ten ticks) keep some 5 300 of them in the air, for nothing slows one, and
    // it is 107 ticks to the edge of a view of ten chunks. Through a list of them that was 28 million boxes a tick; a look
    // along a tick's way is about four cells, in each of which one of them flies where they are spread over what they can
    // reach: some 21 thousand - and about 2 000 that go from one cell to the next.
    PushGrid target_grid_;
    static constexpr double kTargetReach = 0.5;  // half as wide as the widest of them, and of all that flies: a ghast's fireball
    // ...and who of either is a wall to whatever moves (gen::entity_type::Info::solid), by the same cells: few, or nobody -
    // and then no move asks.
    PushGrid wall_grid_;
    // What lives and nothing ticks (a mannequin: no mover), with something a tick of its own
    // would do about its attributes: looked at when the entities tick (refresh_pending_attributes).
    std::vector<entity::Handle> attr_pending_;
    // ...and what lives, nothing ticks, and was hit: its counters, and its death (tick_untickable_vitals).
    std::vector<entity::Handle> vitals_pending_;
    // What lives, has effects and no tick here (tick_untickable_effects); and whose effects changed
    // since the tracker last sent (update_dirty_effects).
    std::vector<entity::Handle> effects_pending_, effects_dirty_;
    std::vector<u32> camera_rows_;  // per player, while anybody looks through another: the row of whom (Tracker::set_cameras)
    // LivingEntity.swingState of what lives and is no player (a player's is in its Player), by slot, of what ever swung:
    // whose it is (a slot is another's once its entity is gone), the pass over the entities its ticks are counted from
    // (next_pass() as it began: SwingState.tick() is the first thing of an entity's baseTick) and how long it lasts.
    struct ArmSwing {
        entity::Handle who = 0;
        u64 from = 0;
        i32 len = 0;
    };
    std::vector<ArmSwing> arm_swings_;
    std::vector<u32> push_scratch_;
    std::vector<u32> effect_given_;                               // effect_on_players_around's answer
    std::vector<entity::Handle> sleep_scratch_;                   // start_sleep_in_bed: what lives near a bed
    std::vector<entity::Handle> stung_scratch_;                   // whom a pufferfish touches (mob_fish.cpp)
    std::vector<u32> cram_scratch_;                               // ...kept over a hit, which may ask who is about
    std::vector<world::BlockAt> blown_;                           // explode(): the blocks one explosion reaches
    std::vector<std::pair<entity::Handle, float>> blast_struck_;  // ...and whom it hurts, by how much
    std::vector<u8> blast_parts_;                                 // ...and of those at its end, which part of a dragon each is
    world::BlastScratch blast_scratch_;
    Gathered gathered_;             // what the blocks of a blast drop
    std::vector<ItemStack> drops_;  // block_drops: what one block gives, until it is popped or collected
    std::vector<ItemStack> mined_;  // ...and what the block a player is breaking gives, from before it goes until after
    struct Knock {                  // what an explosion gives a player's velocity:
        bool pushed = false;        // it was in reach, and is somebody it throws (Player.isPushedByExplosions)
        double v[3] = {0, 0, 0};
    };
    std::vector<Knock> knock_;

    // Commands: the tree, and who may use how much of it.
    cmd::Registry commands_;
    bool stop_requested_ = false;  // /stop was run here
    std::vector<Op> ops_;
    Access access_;  // this game's copy: the hub's is what holds (server/setting.hpp)
    // whitelist.json is being read again, and access_ has the list of before: nobody is put out by it. (The hub puts out who is
    // not on the new one, wherever that is.)
    bool whitelist_is_old_ = false;
    // The `commands` packet per permission level, framed: built when first asked for after a
    // change of the tree, then copied to whoever has that level.
    base::ByteBuf command_frames_[cmd::kOwners + 1];
    u32 command_frames_version_[cmd::kOwners + 1] = {~0u, ~0u, ~0u, ~0u, ~0u};
    u32 commands_sent_ = 0;  // the tree version the players have
    std::vector<u32> select_scratch_;
    std::vector<u32> select_near_;   // ...who is in the box it looks in
    std::vector<u32> select_order_;  // the rows of the players in the order of who is online (Game::select)
};

}  // namespace server
