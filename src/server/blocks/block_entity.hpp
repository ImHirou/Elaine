// SPDX-License-Identifier: GPL-3.0-or-later
// What block entities hold: a chest's 27 stacks (a barrel's too), a furnace's three and its
// timers - of the furnace, the smoker and the blast furnace, which are one block entity that
// cooks by three sets of recipes - a sign's texts, a conduit's prey.
//
// Plain data and functions over it - no world, no packets - so that a furnace runs in a unit
// test and in a benchmark. Where it is in the world, who has it open and what its ticking does
// to the block around it is the game's business (server/blocks/block_entities.cpp); where a block
// entity is, and of which type, is the dimension's (world::BlockEntityRef).
//
// The rules are vanilla's (26.3): ChestBlockEntity, BarrelBlockEntity, AbstractFurnaceBlockEntity
// (serverTick, setItem, canBurn, burn, consumeFuel, getTotalCookTime, getSpeedMultiplier).
//
// Not here: its custom name, its lock and its components (BaseContainerBlockEntity.name /
// lockKey, BlockEntity.components) and the recipes a furnace has used - those are kept beside it
// as the tags they are (`keep`; server/save/saved_tags.cpp) and read where they are acted on: a
// furnace's tick says which recipe it cooked by, the game counts it there (RecipesUsed) and pays
// the experience of it out (server/entities/experience.cpp).
#pragma once

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "item/recipes.hpp"
#include "item/stack.hpp"
#include "server/blocks/spawn_data.hpp"
#include "server/blocks/trial_config.hpp"
#include "server/commands/read_line.hpp"
#include "world/block.hpp"

namespace server {

using item::ItemStack;

// A chest of any kind, a barrel and a shulker box: 27 stacks and who has them open. The containers of redstone
// and a shelf hold fewer of them (Game::container_size).
struct Chest {
    static constexpr u32 kSlots = 27;
    ItemStack items[kSlots];
    i32 x = 0, y = 0, z = 0;
    u16 open = 0;        // ContainerOpenersCounter.openCount: who has it open - players, copper golems
    bool alive = false;  // false: a free entry of the store
    bool waits = false;  // an entry of Game::loot_waits_
    // Of a hopper (which holds five of the stacks): HopperBlockEntity.cooldownTime and tickedGameTime.
    i32 timer = -1;
    u64 ticked = 0;
    bool hopper = false;
    // Of a crafter (which holds nine): the slots that are shut (a bit each: CrafterBlockEntity.containerData 0..8),
    // craftingTicksRemaining, and containerData 9 - a signal holds it.
    bool crafter = false;
    bool triggered = false;
    u16 disabled = 0;
    i32 crafting = 0;
    // Of a shulker box (ShulkerBoxBlockEntity): its animationStatus, and how far up its lid is - progress and
    // progressOld, a tenth a tick. (`open` is its openCount.)
    enum : u8 { kLidClosed, kLidOpening, kLidOpened, kLidClosing };
    u8 lid = kLidClosed;
    bool lid_ticking = false;  // an entry of Game::lids_
    float progress = 0, progress_o = 0;
    // Of the block entities that are a few stacks and a few numbers (Game::numbered): a chiseled bookshelf's
    // lastInteractedSlot [kLastSlot]; a jukebox's ticksSinceSongStarted [kSongTicks], the song that plays, + 1
    // [kSong: 0 while none does], and playlistPosition [kPlaylist: -1 where there is none, which kHasPlaylist says]; a campfire's
    // cookingProgress [kCookProgress ..] and cookingTime [kCookTotal ..], a number a stack. A brewing stand's four numbers as its
    // menu has them (BrewingStandBlockEntity.dataAccess: brewTime, fuel, totalBrewTime, totalFuel), then the reagent it brews
    // with (`ingredient`: an item), which of its three bottle slots held something at its last tick (lastPotionCount, a bit each)
    // and its speedMultiplier, a float's bits. A lectern's page [kPage] and how many its book has [kPageCount].
    enum : u32 {
        kLastSlot = 0,
        kSongTicks = 0,
        kSong = 1,
        kPlaylist = 2,
        kHasPlaylist = 3,
        kCookProgress = 0,
        kCookTotal = 4,
        kBrewTime = 0,
        kBrewFuel = 1,
        kBrewTotal = 2,
        kBrewFuelTotal = 3,
        kBrewReagent = 4,
        kBrewBottles = 5,
        kBrewSpeed = 6,
        kPage = 0,
        kPageCount = 1,
        kNumbers = 8
    };
    i32 num[kNumbers] = {};
    // The count of chests made when this one was (Game::chests_made_): block entities tick in the order they were
    // made, and a hopper and a brewing stand beside it are told apart by it (Game::tick_hoppers).
    u32 made = 0;
    // An entry of Game::tickers_: a jukebox, a campfire, a brewing stand - they tick in the order they were made.
    enum : u8 { kNoTicker, kJukeboxTicker, kCampfireTicker, kBrewingTicker };
    u8 ticker = kNoTicker;
    u16 last_recipe = 0;  // the recipe that a campfire, a brewing stand found last (item::cooking, item::Brewer)
    // Whether what lies in a brewing stand can be brewed, which it asks with every tick: said once, for as long as its three
    // bottles and the reagent are what they were (brewable_now). Null: nobody has asked, or the recipes are others since.
    struct Brewable {
        ItemStack of[4];  // (kept, so that the number of their components is nobody else's meanwhile)
        bool known = false, yes = false;
    };
    std::unique_ptr<Brewable> brewable;
    // What else its tag says - CustomName, lock, components - as a tag: an entry of
    // Game::opaque_, ~0 for none.
    u32 keep = ~0u;
};

// BrewingStandBlockEntity.isBrewable: the reagent is one, and makes something of a bottle that is there
// (server/blocks/brewing.cpp).
bool brewable_now(Chest& stand);

// A block entity that holds one number, or nothing: a comparator (ComparatorBlockEntity.output), a daylight
// detector (which only ticks).
// (A sculk catalyst's number is its entry of Game::spreads_ and one, 0 while nothing spreads from it; a bell's likewise that of
// Game::bells_, 0 while nobody rang it.)
struct Gadget {
    i32 x = 0, y = 0, z = 0;
    i32 value = 0;
    bool alive = false;
    u32 keep = ~0u;  // its components, as a tag: an entry of Game::opaque_
};

// A beacon (BeaconBlockEntity), beside its Gadget - whose kept tag holds its effects by name, its name and its lock
// (server/blocks/beacons.cpp).
struct Beacon {
    u32 gadget = ~0u;         // its Gadget; ~0: a free entry
    i32 last_check_y = 0;     // lastCheckY: how far up the look for its beam has come
    bool beam = false;        // !beamSections.isEmpty(): the last look found a beam
    bool checking = false;    // !checkingBeamSections.isEmpty(): the look under way has found one so far
    i32 data[3] = {0, 0, 0};  // its ContainerData: levels, primary and secondary (BeaconMenu.encodeEffect: id + 1, 0 none)
};

// A vault (VaultBlockEntity), beside its Gadget - whose kept tag is what it saves (server/blocks/vaults.cpp).
struct Vault {
    u32 gadget = ~0u;     // its Gadget; ~0: a free entry
    bool parsed = false;  // what its Gadget's kept tag says has been read into this (show_vault)
    // VaultConfig
    std::string loot_table;  // lootTable
    double activation_range = 4.0, deactivation_range = 4.5;
    ItemStack key;              // keyItem
    std::string display_table;  // overrideLootTableToDisplay; "" for none
    // VaultServerData
    std::vector<Uuid> rewarded;       // rewardedPlayers, the first rewarded first (128 at the most)
    i64 resumes_at = 0;               // stateUpdatingResumesAt
    std::vector<ItemStack> to_eject;  // itemsToEject: the last is thrown out first
    i64 last_fail = 0;                // lastInsertFailTimestamp
    i32 total_ejections = 0;          // totalEjectionsNeeded
    // VaultSharedData
    ItemStack display;            // displayItem
    std::vector<Uuid> connected;  // connectedPlayers
    double particles_range = 4.5;
    bool server_dirty = false, shared_dirty = false;  // isDirty, of each
};

// A bee nest or a beehive (BeehiveBlockEntity), beside its Gadget - whose `value` is its entry of Game::hives_ and
// one, and whose kept tag holds its components (server/blocks/hives.cpp).
struct Hive {
    // BeehiveBlockEntity.BeeData: an occupant as the BEES component holds it (Bees.STREAM_CODEC) - its type and its
    // tag without the id (TypedEntityData), as a tag of its own (the type byte, then the payload) - and the ticks it
    // has been in, and is to be in at the least.
    struct Bee {
        u32 type = 0;
        std::vector<u8> tag;
        i32 ticks = 0, least = 0;
    };
    u32 gadget = ~0u;         // its Gadget; ~0: a free entry
    std::vector<Bee> bees;    // three at the most from a bee; any number from a tag (vanilla reads them all)
    bool has_flower = false;  // savedFlowerPos
    i32 flower[3] = {0, 0, 0};
};

// A command block (CommandBlockEntity and its BaseCommandBlock), beside its Gadget - whose `value` is its entry of
// Game::command_blocks_ and one, and whose kept tag holds its components (server/blocks/command_blocks.cpp).
struct CommandBlockState {
    u32 gadget = ~0u;  // its Gadget; ~0: a free entry
    std::string command;
    ReadLine read;                // ...as it was last read
    i32 success = 0;              // successCount: what a comparator reads, and a conditional block behind it
    bool track_output = true;     // trackOutput
    std::vector<u8> last_output;  // lastOutput, a text as a tag of its own (type, payload); none: empty
    std::vector<u8> custom_name;  // customName, likewise; none: empty (its name is "@")
    bool update_last_execution = true;
    i64 last_execution = -1;                                         // the game time it last ran in; -1: none
    bool powered = false, automatic = false, condition_met = false;  // CommandBlockEntity: powered, auto, conditionMet
};

// An end gateway (TheEndGatewayBlockEntity), beside its Gadget - whose `value` is its entry of Game::gateways_ and one,
// and whose kept tag holds its components (server/blocks/portal_blocks.cpp).
struct Gateway {
    u32 gadget = ~0u;                // its Gadget; ~0: a free entry
    i64 age = 0;                     // age: one more every tick (saved, as "Age")
    i32 cooldown = 0;                // teleportCooldown: the ticks until it hands on again (not saved)
    bool exit = false;               // exitPortal is not null
    i32 exit_portal[3] = {0, 0, 0};  // exitPortal (saved, as "exit_portal")
    bool exact = false;              // exactTeleport (saved, as "ExactTeleport", where it is true)
};

// A spawner (SpawnerBlockEntity and its BaseSpawner), beside its Gadget - whose `value` is its entry of Game::spawners_ and
// one, and whose kept tag holds its components (server/blocks/spawners.cpp). Or a cart's (MinecartSpawner): the same BaseSpawner,
// kept with the cart (Cart::spawner), where that is by now.
struct SpawnerState {
    u32 gadget = ~0u;  // its Gadget; ~0: a free entry, or a cart's
    u32 cart = ~0u;    // the slot of the cart that carries it
    i32 delay = 20, min_delay = 200, max_delay = 800, count = 4, max_nearby = 6, player_range = 16, range = 4;
    std::vector<WeightedSpawn> potentials;  // spawnPotentials, in their order
    // nextSpawnData - which in vanilla may be one object with an entry of the potentials (the one drawn, or the one
    // a tag without potentials stands for): what is done to one is done to both. kOwn: `own`; kNoNext: none yet.
    static constexpr i32 kOwn = -1, kNoNext = -2;
    i32 next = kNoNext;
    SpawnData own;
    SpawnData* next_data() { return next >= 0 ? &potentials[static_cast<u32>(next)].data : next == kOwn ? &own : nullptr; }
    const SpawnData* next_data() const { return const_cast<SpawnerState*>(this)->next_data(); }
};

// A creaking heart (CreakingHeartBlockEntity), beside its Gadget - whose `value` is its entry of Game::hearts_ and one, and
// whose kept tag holds its components (server/blocks/creaking_hearts.cpp).
struct CreakingHeart {
    // creakingInfo, an Either<Creaking, UUID>: none; the creaking itself (`who`, and its UUID); or its UUID alone.
    enum : u8 { kNobody, kItself, kItsUuid };
    u32 gadget = ~0u;  // its Gadget; ~0: a free entry
    u8 info = kNobody;
    u64 who = 0;                   // an entity::Handle, of kItself
    Uuid uuid{};                   // saved, as "creaking"
    i64 ticks_existed = 0;         // ticksExisted: since its creaking was last known by its UUID alone
    i32 ticker = 0;                // ticker: the ticks until it looks about again
    i32 emitter = 0;               // emitter: what is left of the hundred ticks a blow is on its way for
    double target[3] = {0, 0, 0};  // emitterTarget: the middle of its creaking, while `emitter` is
    i32 output = 0;                // outputSignal: what a comparator reads
};

// SculkSpreader.ChargeCursor: a charge on its way through the sculk around a catalyst.
struct SculkCursor {
    i32 x = 0, y = 0, z = 0;
    i32 charge = 0;        // 0 .. 1000
    i32 update_delay = 0;  // the ticks until it moves again
    u8 decay_delay = 1;    // how often it may still stand on what is no sculk without being lost (0 .. 1)
    i8 facings = -1;       // the faces of the vein it came by, a bit a Direction; -1: none yet (null)
};
// SculkSpreader, of one catalyst (createLevelSpreader): its cursors, thirty-two at most.
struct SculkSpread {
    static constexpr u32 kMaxCursors = 32;
    u32 gadget = ~0u;  // whose it is (Game::gadgets_); ~0: its catalyst is gone
    std::vector<SculkCursor> cursors;
};

struct Furnace {
    static constexpr u32 kInput = 0, kFuel = 1, kResult = 2, kSlots = 3;
    static constexpr u32 kDataCount = 4;  // AbstractFurnaceMenu.DATA_COUNT

    // What one tick did beyond the furnace itself.
    struct Ticked {
        bool lit_changed = false;  // the block's `lit` property has to follow
        bool changed = false;      // setChanged: fuel was lit, a thing was cooked, or it went on or out
        bool lit = false;
        ItemStack spilled;  // consumeFuel: the remainder of a fuel that left more fuel behind it drops out
        // setRecipeUsed: a thing was cooked this tick - by this recipe (item::cooking_name), + 1; 0: none was.
        u16 cooked = 0;
    };

    // What a fuel burns for and how fast it cooks where its stack says so itself (item::said_fuel): worked out by the game, with
    // the block. Asked once for each that is lit. False: the stack says nothing of it.
    struct SaysFuel {
        bool (*of)(void* game, const Furnace& f, i32& burns, float& speed);
        void* game;
    };

    ItemStack items[kSlots];
    // AbstractFurnaceBlockEntity.dataAccess, in its order: a menu shows these four.
    i32 lit_remaining = 0;  // litTimeRemaining: ticks the fuel in the fire still burns
    i32 lit_total = 0;      // litTotalTime: what that fuel burned for in all
    i32 cook = 0;           // cookingTimer: ticks the input has been cooking
    i32 cook_total = 0;     // cookingTotalTime: ticks it takes
    // speedMultiplier: of the fuel that was lit last - 1 in a furnace, 2 in a smoker or a blast
    // furnace, and 1 in any of them until a fuel has been lit. The cooking time is divided by it.
    float speed = 1.0f;
    item::Cooker type = item::Cooker::kSmelting;  // recipeType: which of the three it is
    u16 last_recipe = 0;                          // quickCheck: the recipe it found last (item::cooking)
    i32 x = 0, y = 0, z = 0;
    bool alive = false;
    u32 keep = ~0u;  // as Chest::keep: the recipes it has used (experience it owes), for one

    i32 data(u32 i) const { return i == 0 ? lit_remaining : i == 1 ? lit_total : i == 2 ? cook : cook_total; }
    // Nothing a tick would change: not burning, nothing cooked half-way, and not both an input
    // and a fuel to start with. The test a bulk tick asks first.
    bool idle() const { return lit_remaining <= 0 && cook <= 0 && (items[kInput].empty() || items[kFuel].empty()); }

    // AbstractFurnaceBlockEntity.setItem: another kind of input starts cooking from nothing.
    void set_item(u32 slot, ItemStack stack);
    // AbstractFurnaceBlockEntity.serverTick
    Ticked tick(SaysFuel says = {});
};

// A sign of any of the four kinds: its two texts, each as SignText's StreamCodec writes it (the
// form of the item components sign_text_front / sign_text_back; empty: SignText.EMPTY), and who
// may write on it just now (SignBlockEntity; server/blocks/signs.cpp).
struct Sign {
    std::vector<u8> text[2];  // front, back
    i32 x = 0, y = 0, z = 0;
    u32 keep = ~0u;       // its components, as a tag: as Chest::keep
    u64 editor = 0;       // playerWhoMayEdit, by its entity::Handle; 0: nobody
    u32 editor_at = ~0u;  // ...and while somebody may, its place among SignEditors::open
    bool waxed = false;
    bool allow_op = false;  // allow_op_features: the click commands of its lines are run
    bool alive = false;
};

// SignText.asMutable().asImmutable(), of a text as Sign::text has it: what a filter made of its lines is the lines again.
void drop_filtered_lines(base::ByteBuf& text);

// The signs somebody may write on just now, so that a tick need not look at every sign there is. One is among them once,
// however often it is clicked, and no longer than it has an editor.
struct SignEditors {
    std::vector<u32> open;                                     // indices into `signs`
    void let(std::vector<Sign>& signs, u32 data, u64 editor);  // SignBlockEntity.setAllowedPlayerEditor(uuid)
    void end(std::vector<Sign>& signs, u32 data);              // ...(null)
};

// What a head's block entity, or a banner's, saves of its own (SkullBlockEntity / BannerBlockEntity.saveAdditional,
// in its order): an entry of its tag, and the item component it is - whose codec is the entry's. A head or a
// banner is a Gadget whose kept tag holds these beside its components (server/blocks/heads.cpp).
struct DecorEntry {
    std::string_view name;
    u32 component;
};
std::span<const DecorEntry> decor_entries(bool banner);

// What one holds that is not there yet - a chest in the layers of a flat world that nobody has opened (Game::block_entity_at) -
// to whoever only looks: nothing, in as many places as a chest has.
inline constinit const ItemStack kNoStacks[Chest::kSlots]{};

// A Container at a block, as a hopper sees it (HopperBlockEntity.getContainerAt): the stacks of its halves -
// one, or the two of a pair of chests - `size` to a half; of a furnace its three, and the furnace.
struct ContainerView {
    u32 hold = ~0u;  // no block, but a cart or a boat that holds something (Game::holds_, by its slot): getEntityContainer
    ItemStack* part[2] = {nullptr, nullptr};
    u32 chest[2] = {~0u, ~0u};  // entries of Game::chests_
    proto::BlockPos pos[2] = {};
    Furnace* furnace = nullptr;
    const Chest* crafter = nullptr;  // (a crafter takes by a rule of its own)
    u32 count = 0, size = 0, kind = 0;
    // Of a composter, which has no stacks (count 0): its state as it was asked for, and whether it has had its one change since
    // (ComposterBlock.InputContainer.changed).
    world::BlockState composter = 0;
    bool spent = false;
    // With no container to be had: the block is one all the same, and hides what stands or lies in its place (any_container_at).
    bool hides = false;
};

// A block a piston is moving (PistonMovingBlockEntity): what it is, which way its piston points, and how far
// along it is - half the way a tick.
struct MovingPiston {
    i32 x = 0, y = 0, z = 0;
    world::BlockState moved = 0;  // movedState
    u8 direction = 0;             // the piston's facing
    bool extending = false;       // pushed out (else pulled back)
    bool source = false;          // isSourcePiston: it is the piston's own head, or its base on the way back
    float progress = 0, progress_o = 0;
    u64 last_ticked = 0;  // the game time of its last tick
    bool alive = false;
};

// A conduit (ConduitBlockEntity): what it found around it when it last looked, and whom it hunts.
struct Conduit {
    i32 x = 0, y = 0, z = 0;
    Uuid target{};  // destroyTarget, while `hunting`
    bool hunting = false;
    bool active = false;   // isActive: water all around it and a frame of sixteen blocks or more, as of its last look
    i64 next_ambient = 0;  // nextAmbientSoundActivation
    u32 keep = ~0u;        // its components, as a tag: as Chest::keep
    bool alive = false;
};

}  // namespace server
