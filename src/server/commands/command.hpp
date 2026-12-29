// SPDX-License-Identifier: GPL-3.0-or-later
// Commands: the tree every "/..." line is read against, and how one is added to it.
//
// The tree and its reading are Brigadier's (com.mojang.brigadier 1.3.11, as vanilla 26.4 ships
// it) - literal and argument nodes, children tried in the order they were added, a literal
// that matches shutting out its argument siblings, the same errors at the same cursor - because
// a client holds a copy of the tree (the `commands` packet) and reads the line against it while
// it is typed: what it shows as valid must be what the server takes.
//
// Adding a command is one line per way of writing it:
//
//     reg.add("give <targets:players> <item:item> [<count:int(1)>]", cmd::kGamemasters, &give);
//     reg.add("tp <targets:entities> <location:vec3> facing entity <facingEntity:entity>", ...);
//     reg.add("fill <from:block_pos> <to:block_pos> <block:block_state> [(outline|hollow)]", ...);
//
//     word                a literal
//     <name:type>         an argument; types below (Type), numbers take bounds: int(1), float(0,2). What is of a loot table - a
//                         table, a predicate, a modifier, a provider, a slot source - takes the name of what it is checked in
//                         (minecraft:context_key_set): loot_table(fishing); left out it is the usual one of its type
//     <name:type=a|b>     ...that these words are suggested for, whatever its type would
//                         (vanilla's SuggestLiteralString: "tick rate" offers 20 - by itself, a client is told the words)
//     <name:type=@list>   ...or the texts of a list the game has at that moment ("pardon" offers who
//                         is banned): it is asked for them by that name (Registry::Asked::list). `=@@list`: these are held
//                         against what is typed as identifiers are (suggestResource), not as words (suggest)
//     (a|b|c)             one literal of several, each followed by the rest of the line
//     @2<name:type>, @2word  one that asks for a permission level of its own, and all behind it: whoever has less has no such
//                         node ("random value <range>" is anybody's, the sequence behind it a gamemaster's)
//     [ ... ]             optional from here on: the command also runs without what follows.
//                         Brackets nest and close at the end of the line.
//
// Lines that begin alike share their nodes, so the commands of one name are written out as
// vanilla writes its usage; children keep the order in which lines first named them.
//
// A handler is a plain function and a pointer of its own - nothing a script could not hold:
//
//     i32 give(cmd::Invocation& in);   // what it came to: the int that vanilla's `.executes` returns, which `store result`,
//                                      // `return run` and a command block go by. It failed where it said so (in.fail(...))
//
// It reads what was typed by name (in.integer("count"), in.has("hollow")), asks the game for
// what a name stands for once the line runs (Game::select: "@e[type=item]" is whoever matches
// *now*), and answers through in.success / in.fail. This is the whole surface a plugin needs:
// a plugin's command will be the same registration with one C trampoline as the handler and what
// names the module's function as `user` (docs/plugins.md).
//
// To read a line is a cold path, and allocates as it pleases: one that a person types is rate-limited (Game::on_chat_command),
// and one that a pack or a command block says over and over is read once (server/commands/kept_lines.hpp). To run one is not - a
// pack runs thousands with every tick -: what a handler is given of it is names and pointers, and what nobody hears it does not
// put into words (Invocation::heard). A game's thread only.
#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "item/stack.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "text/text.hpp"
#include "world/block.hpp"

namespace server {

class Game;
struct SlotSource;     // server/items/slot_source.hpp
struct ItemModifier;   // server/items/item_modifier.hpp
struct LootTable;      // server/items/loot_table.hpp
class KnownLoot;       // server/items/loot_validation.hpp
struct LootLine;       // ...
struct LootCondition;  // server/items/loot_context.hpp
struct LootNumber;     // ...
namespace packs {
struct Library;   // server/packs/library.hpp
class Allowance;  // server/packs/allowance.hpp
}  // namespace packs
namespace chat {  // server/chat_session.hpp
struct Signed;
struct SignedArguments;
}  // namespace chat

namespace cmd {

inline constexpr u32 kNone = ~0u;

// PermissionLevel: what a command asks for, what a source has.
enum Level : u8 { kAll = 0, kModerators = 1, kGamemasters = 2, kAdmins = 3, kOwners = 4 };

// What an argument is read as: the argument types of vanilla that have a parser here.
enum class Type : u8 {
    kBool,               // bool
    kInt,                // int, int(min), int(min,max)
    kFloat,              // float, ...
    kDouble,             // double, ...
    kWord,               // word: up to the next space
    kString,             // string: a word, or "a quoted phrase"
    kGreedy,             // greedy: the rest of the line
    kEntity,             // entity: one entity - a name, a UUID or a selector
    kEntities,           // entities: any number
    kPlayer,             // player: one player
    kPlayers,            // players: any number
    kProfile,            // profile: players by name, online or not (GameProfileArgument)
    kBlockPos,           // block_pos: "1 2 3", "~ ~1 ~", "^ ^ ^2"
    kVec3,               // vec3: the same with fractions; whole numbers mean the middle of the block
    kVec2,               // vec2: x and z, as vec3 has them, or "^ ^" (c[1]: the source's own height)
    kRotation,           // rotation: yaw and pitch
    kBlockState,         // block_state: stone, oak_stairs[facing=east]
    kBlockPredicate,     // block_predicate: the same, or #tag
    kItem,               // item: stone, diamond_sword[damage=3,!lore]
    kItemPredicate,      // item_predicate: stone, #tag, *
    kIdentifier,         // identifier: namespace:path
    kSound,              // sound: an identifier the client completes from the sounds it has
    kSummonable,         // summonable: an entity type /summon takes
    kMessage,            // message: the rest of the line, as chat
    kAnchor,             // anchor: feet or eyes
    kTime,               // time, time(min): a number of ticks - "10", "10t", "3s", "1.5d"
    kClock,              // clock: a world clock (minecraft:world_clock)
    kTimeline,           // timeline: a timeline (minecraft:timeline); the server suggests them
    kTimeMarker,         // time_marker: an identifier; the server suggests a clock's time markers
    kNbtCompound,        // nbt_compound: {a:1b} - a compound tag as text (CompoundTagArgument)
    kNbtTag,             // nbt_tag: any tag as text (NbtTagArgument)
    kNbtPath,            // nbt_path: Items[{Slot:0b}].id
    kComponent,          // component: a text component as SNBT - "hi", {text:"hi",color:"red"}
    kGamemode,           // gamemode: survival, creative, adventure or spectator (the id in `integer`)
    kStorage,            // storage: the identifier of a command storage; the server suggests those there are
    kAttribute,          // attribute: an entity attribute (minecraft:attribute), its id in `integer`
    kAttributeModifier,  // attribute_modifier: an identifier; the server suggests the modifiers the line's attribute has
    kDamageType,         // damage_type: a kind of damage (minecraft:damage_type), its id in `integer`
    kEffectOrTag,     // effect_or_tag: an effect (minecraft:mob_effect), its id in `integer`, or "#" and a tag of them: `text`,
                      // `flag`
    kSwingAnimation,  // swing_animation: none, whack or stab - SwingAnimationType, its network id in `integer`
    // structure: a structure or "#" and a tag of them (ResourceOrTagArgument over minecraft:worldgen/structure, which looks them
    // up as it reads): the identifier in `text`, `flag` for a tag. The server suggests them (a client has no list of structures).
    kStructure,
    // biome_or_tag, poi_or_tag: a biome or a point of interest, or "#" and a tag of them (ResourceOrTagArgument, which looks
    // them up as it reads). `text`, `flag` for a tag.
    kBiomeOrTag,
    kPoiOrTag,
    // dimension: the name of a dimension (DimensionArgument: an identifier as it is read - whether there is such a
    // dimension is asked when the line runs). A client completes it from the dimensions its login named.
    kDimension,
    kBossBar,  // boss_bar: an identifier; the server suggests the bars /bossbar has made
    // slot_source: which slots of somebody - a name ("container.*": `text`), or a slot source as SNBT (SlotSourceArgument).
    // `slots`.
    kSlotSource,
    // loot_modifier: an item modifier as SNBT, or the name of one that a data pack has (ResourceOrIdArgument).
    // `modifier`.
    kLootModifier,
    // ---- the scoreboard's (server/commands/scoreboard.cpp)
    kObjective,         // objective: the name of one, as it is read; the server suggests those there are
    kTriggerObjective,  // trigger_objective: the same, but that those are suggested which `/trigger` could write
    kCriteria,          // criteria: what an objective counts (ObjectiveCriteria), its number (criterion::Id) in `integer`
    kOperation,         // operation: =, +=, ... - its place among kOperations in `integer`
    kDisplaySlot,       // display_slot: where one is shown (DisplaySlot), its id in `integer`
    kStyle,             // style: a style as SNBT - {color:"red",bold:true}: `tag`
    // score_holder, score_holders: whose score - a selector, or any name there is or is not (server/records/score_holders.hpp,
    // which is how a command asks who they are). `text`, `selector`. The server suggests who is online.
    kScoreHolder,
    kScoreHolders,
    kTeam,       // team: the name of a team (TeamArgument); whether there is one is asked when the line runs
    kTeamColor,  // team_color: one of TeamColor's sixteen, by its name in `text`, its id in `integer` (TeamColorArgument)
    // recipe: the id of a recipe there is (ResourceArgument over minecraft:recipe) - whether it can be learnt is asked when the
    // line runs. The server suggests them (a client has no list of recipes).
    kRecipe,
    // advancement: the identifier of an advancement there is (ResourceArgument over minecraft:advancement); the server suggests
    // them, as a structure's. criterion: the rest of the line; the server suggests the criteria of the advancement the line
    // names.
    kAdvancement,
    kCriterion,
    // ---- what a command shows (server/commands/shown.hpp)
    kParticle,    // particle: a particle and its options - dust{color:[1,0,0],scale:2}: its type in `integer`, all of it in `tag`
                  // as a packet has it (server::Particle::wire)
    kDialog,      // dialog: the name of one of minecraft:dialog, its id in `integer` - or one written out, which is `tag`, and -1
    kPostEffect,  // post_effect: an identifier the client completes from the shaders it has
    kVec3Exact,   // vec3_exact: a vec3 whose whole numbers are those numbers (Vec3Argument.vec3(false)): `coords`
    // ---- the land's (server/commands/land.hpp)
    // column_pos: x and z, whole numbers or "~" and what is added, or "^ ^" (ColumnPosArgument); as vec2 has them in `coords`
    kColumnPos,
    kBiome,  // biome: a biome (ResourceArgument over minecraft:worldgen/biome), its id in `integer`
    // feature: a feature by its name (ResourceOrIdArgument over minecraft:worldgen/feature), its row in `integer`. (One that is
    // written out as SNBT is refused.)
    kFeature,
    // structure_key, template_pool: the name of a structure, a template pool there is (ResourceArgument). template: of a template
    // - whether there is one is the command's to say. The server suggests all three.
    kStructureKey,
    kTemplatePool,
    kTemplate,
    kTemplateRotation,  // template_rotation, template_mirror: Rotation and Mirror by their names, the ordinal in `integer`
    kTemplateMirror,
    // ---- /enchant, /random, /fetchprofile, /stopwatch
    kIntRange,     // int_range: "1..6", "3", "..5", "2.." (RangeArgument.Ints): `range`
    kUuid,         // uuid: `uuid` (UuidArgument)
    kEnchantment,  // enchantment: one of minecraft:enchantment, its id in `integer`
    kStopwatch,    // stopwatch: an identifier; the server suggests the stopwatches there are
    // ---- of loot tables (ResourceOrIdArgument: the name of one there is, a pack's or the jar's, or one as SNBT). The server
    // suggests the names. loot_table: `table`; loot_predicate: `condition`; int_provider, float_provider: `provider`.
    // Of a table and of a provider that is a name `text` is that.
    kLootTable,
    kLootPredicate,
    kIntProvider,
    kFloatProvider,
    kSlot,      // slot: the name of one slot of somebody (SlotArgument), its number in `integer`
    kHexColor,  // hex_color: "F00" or "FF0000" (HexColorArgument): 0xFFRRGGBB in `integer`
    // ---- the data packs' (docs/conventions/data-packs.md)
    // function: the name of a function, or "#" and a tag of them (FunctionArgument): the identifier in `text`, `flag` for a tag.
    // Whether there is one is asked when the line runs; the server suggests them.
    kFunction,
    // ---- /execute
    kFloatRange,  // float_range: "0..5.2", "-5.4" (RangeArgument.Floats): `range`
    kSwizzle,     // swizzle: some of x, y and z, each once (SwizzleArgument): a bit each in `integer`
    kHeightmap,   // heightmap: one of kHeightmaps, its place among them in `integer` (HeightmapTypeArgument)
    // ---- /test. tests: those of minecraft:test_instance that a pattern takes, `*` and `?` in it (ResourceSelectorArgument): the
    // pattern in `text`; that there is none is the command's to say. The server suggests their names.
    kTests,
};
inline constexpr std::string_view kTemplateRotations[] = {"none", "clockwise_90", "180", "counterclockwise_90"};
inline constexpr std::string_view kTemplateMirrors[] = {"none", "left_right", "front_back"};

inline constexpr std::string_view kOperations[] = {"=", "+=", "-=", "*=", "/=", "%=", "<", ">", "><"};

// HeightmapTypeArgument: Heightmap.Types that are kept in a world.
inline constexpr std::string_view kHeightmaps[] = {"world_surface", "ocean_floor", "motion_blocking",
                                                   "motion_blocking_no_leaves"};

// What a node that goes on elsewhere makes of who runs the line (Brigadier's `redirect` and `fork`, and their modifiers): a part
// of
// `/execute`, or `return run`. The game's to carry out, for the arguments the line has at it (server/commands/execute.cpp).
enum class Stage : u8 {
    kNothing,    // `execute run`, and an alias, which is another word for the node it goes on at
    kReturnRun,  // ReturnCommand.ReturnFromCommandCustomModifier
    // ---- another source, or several
    kAs,
    kAt,
    kPositioned,
    kPositionedAs,
    kPositionedOver,
    kRotated,
    kRotatedAs,
    kFacing,
    kFacingEntity,
    kAlign,
    kAnchored,
    kIn,
    kSummon,
    kOn,  // `which`: a Relation
    // ---- the same, with a callback (`wanted`: `store result`, and not `success`)
    kStoreScore,
    kStoreBar,   // `which`: 0 its value, 1 its greatest
    kStoreData,  // `which`: a Number
    // ---- the same, or none (`wanted`: `if`, and not `unless`)
    kIfBlock,
    kIfBiome,
    kIfLoaded,
    kIfDimension,
    kIfScore,    // `which`: a Compare
    kIfScoreIn,  // `matches`
    kIfBlocks,   // `which`: 1 `masked`, 0 `all`
    kIfEntity,
    kIfPredicate,
    kIfFunction,  // ExecuteCommand.ExecuteIfFunctionCustomModifier
    kIfStopwatch,
    kIfData,
    kIfItems,
    kIfSlots,
    // ---- no stage, but a command that takes what comes behind it into its own hands (CustomCommandExecutor): Registry::end
    kReturn,
    kReturnFail,
    kFunction,
    kTrace,  // `debug function`
};
enum class Relation : u8 { kOwner, kLeasher, kTarget, kAttacker, kVehicle, kController, kOrigin, kPassengers };
enum class Number : u8 { kInt, kFloat, kShort, kLong, kDouble, kByte };
enum class Compare : u8 { kEqual, kLess, kLessOrEqual, kGreater, kGreaterOrEqual };
struct Onward {
    Stage stage = Stage::kNothing;
    bool forks = false;  // it may be any number, and what is wrong is told to nobody (CommandNode.isFork)
    bool wanted = false;
    u8 which = 0;
};

// "~1": relative to where the source is; "^1": along where it looks (all three or none).
struct Coordinate {
    double value = 0;
    bool relative = false;
};
struct Coordinates {
    Coordinate c[3];     // x y z, or left up forwards - or yaw, pitch
    bool local = false;  // "^ ^ ^"
    bool flat =
        false;  // ...of two, "^ ^": to the left and ahead over the ground, wherever up or down it looks (LocalCoordinates.XZ)
};

// MinMaxBounds: "3", "1..5", "..5", "2..".
struct Range {
    double min = 0, max = 0;
    bool has_min = false, has_max = false;
    bool matches(double v) const { return !(has_min && min > v) && !(has_max && max < v); }
};

// EntitySelector: what "Steve", a UUID or "@e[type=cow,distance=..5]" came to. Who it names
// is decided when the command runs (Game::select).
struct Selector {
    enum Order : u8 { kArbitrary, kNearest, kFurthest, kRandom };
    struct Test {
        enum Kind : u8 { kName, kType, kTypeTag, kGamemode, kTag, kTeam, kAlive, kNbt, kAdvancements, kPredicate } kind;
        bool inverted = false;
        u32 id = 0;            // kType: the entity type. kGamemode: the GameType id
        std::string text;      // kName, kTag, kTeam; kPredicate: what the predicate is called
        std::vector<u16> ids;  // kTypeTag: the entity types of the tag
        std::vector<u8> nbt;   // kNbt: the compound the entity's tag is to hold, in the network form
        // kAdvancements: an advancement that is to be done or not, a criterion that is to be met or not - each by its number
        // (server/records/advancements.hpp), advancement::kNone for one that there is not: nobody is anything with that.
        struct Progress {
            u32 number;
            bool criterion, wanted;
        };
        std::vector<Progress> progress = {};
    };
    i32 max_results = 0;
    bool includes_entities = false;  // may name something that is not a player
    bool world_limited = false;
    bool current_entity = false;  // @s
    bool uses_selector = false;   // written with '@'
    Order order = kArbitrary;
    bool by_name = false, by_uuid = false;
    std::string name;
    Uuid uuid;
    u32 type = kNone;  // every match is of this entity type
    bool has_distance = false, has_level = false, has_rot_x = false, has_rot_y = false;
    Range distance, level, rot_x, rot_y;
    bool has_pos[3] = {false, false, false}, has_delta[3] = {false, false, false};
    double pos[3] = {0, 0, 0}, delta[3] = {0, 0, 0};
    std::vector<Test> tests;
    // scores={foo=10,bar=1..5}: of each objective a score, and within that - asked of the scoreboard once for all whom the rest
    // of the selector names (Game::with_scores).
    std::vector<std::pair<std::string, Range>> scores;
};

// BlockStateParser's result: a block and the properties that were spelled out - or, for a
// predicate, possibly a tag.
struct BlockArg {
    u32 block = 0;
    world::BlockState state = 0;             // the block's default state with the given properties set
    std::vector<std::pair<u16, u16>> given;  // (index of the property in the block, index of its value)
    bool is_tag = false;
    std::vector<u16> tag_blocks;                                 // the blocks of the tag
    std::vector<std::pair<std::string, std::string>> tag_given;  // a tag's properties stay words
    // `stone{...}`: the tag behind it, in the network form (type, payload); empty for none. What
    // a block entity is to be loaded from - or, of a predicate, what one has to hold.
    std::vector<u8> nbt;
    // BlockPredicateArgument's predicates: is `s` what was named?
    bool test(world::BlockState s) const;
};

// What an item predicate asks of a stack beside its item: "[damage=3,count~{min:2}]" (server/commands/item_predicate.cpp).
struct ItemTest;

// ItemParser's result, and ItemPredicateArgument's: an item, a tag, or "*".
struct ItemArg {
    u32 item = 0;
    bool any = false, is_tag = false;
    std::vector<u16> tag_items;
    // An item (not a predicate): one of it with the components that were spelled out,
    // "diamond_sword[damage=3,!lore]" - ItemInput's item and patch.
    item::ItemStack stack;
    std::shared_ptr<const ItemTest> tests = nullptr;  // a predicate's; null: none
    bool test(const item::ItemStack& s) const;
};

// MessageArgument.Part: a selector inside a message, and where it stands in the text. Or one in a text component - the holder of
// a score, whom it names, whose data it shows -: `text`, as it is written there.
struct MessagePart {
    u32 start = 0, end = 0;
    Selector selector;
    std::string text;
    bool tag = false;  // the text shows what they have (NbtContents, EntityDataSource), and not only who they are
};

struct Value {
    Type type{};
    u32 start = 0, end = 0;  // where it stands in the line
    bool flag = false;
    i32 integer = 0;
    double number = 0;
    std::string text;  // a string as read (quotes and escapes resolved), an identifier in full
    Coordinates coords;
    Selector selector;
    BlockArg block;
    ItemArg item;
    std::vector<MessagePart> parts;  // a message's selectors, for a source that may use them; a component's scores'
    // A tag in the network form (type, payload): what an nbt argument read, and a component as
    // text::transcode wrote it.
    std::vector<u8> tag;
    nbt::Path path;
    std::shared_ptr<const SlotSource> slots;
    std::shared_ptr<const ItemModifier> modifier;
    Range range;
    Uuid uuid{};
    std::shared_ptr<const LootTable> table;
    std::shared_ptr<const LootCondition> condition;
    std::shared_ptr<const LootNumber> provider;
};

// A parser's complaint: CommandSyntaxException. `cursor` is where in the line (createWithContext),
// -1 for one that names no place.
struct Error {
    text::Text message;
    i32 cursor = -1;
    // What a caller may want to tell apart: EntitySelectorParser.ERROR_MISSING_SELECTOR_TYPE and
    // ERROR_UNKNOWN_SELECTOR_TYPE, after which a message takes its '@' as text. ValidationWrapper.ERROR_VALIDATION_FAILED: what a
    // line names of loot asks for what its context has not - `detail` says what, for the log.
    enum Kind : u8 { kOther, kNoSelectorType, kNotValid } kind = kOther;
    std::string detail = {};
};

class Listener;

// Who runs a command, and who is told what comes of it: CommandSourceStack, which keeps the two apart. (`execute as` makes
// another the one that runs it, and tells who typed it as before.) A handler asks neither here: who it is, are Game::entity_of
// and player_of, or Commands::self where it has to be somebody; what it has to say it says by Invocation.
struct Source {
    // ---- who is told: its CommandSource. It is of the dimension the line began in, whichever the command is run in.
    enum Ear : u8 {
        kNobody,   // CommandSource.NULL: a sign's, a lectern's, that of a command block that keeps no output
        kConsole,  // MinecraftServer
        kRemote,   // RconConsoleSource: `listener`
        kPlayer,   // ServerPlayer.commandSource: of `ear`
        kBlock,    // BaseCommandBlock.CloseableCommandBlockSource: of the block below, into whose LastOutput it goes
        kCart,     // ...of the cart with a command block `ear`
        kTrace,    // DebugCommand.Tracer: the file of the trace `ear` of the run that the game of the dimension `home` is at
    };
    Ear told = kConsole;
    // The console is told what a player typed who has gone since (Game::Gate::still_may): the operators read of it as of any
    // player's.
    bool was_player = false;
    bool silent = false;  // CommandSourceStack.silent (withSuppressedOutput): nothing is said, not even to who runs it
    u64 ear = 0;          // an entity::Handle, which names its dimension (entity::handle_dimension)
    Uuid ear_uuid{};      // of the player that is told, who typed it
    // A console that is told what its line came to, and the log is not. It is handed on when the last copy of this source has
    // gone (server/commands/listener.hpp): none is kept for longer than its line may still say something.
    std::shared_ptr<Listener> listener;
    std::shared_ptr<const Source> asker;  // kTrace: who asked for it, and is told what comes when it is over (Game::for_later)
    // The command block that runs it, whether or not it keeps what it is told: its Gadget, and where that is.
    u32 block = kNone;
    i32 block_x = 0, block_y = 0, block_z = 0;
    u8 home = 0;  // ...in which dimension (kBlock, kTrace)

    // ---- who it is: getEntity
    u64 entity = 0;  // an entity::Handle; 0: nobody
    Uuid uuid{};
    bool is_player = false;
    // What it is called (its NamesProvider), where that is not what its entity is called: "Server", a command block's name,
    // "Sign".
    std::string name;

    // ---- where it is, how it is turned, and what it may
    u8 level = kAll;  // its permission level
    // CommandSourceStack.getLevel, by the dimension's index. Where "here" is, while its entity may be somewhere else.
    u8 dimension = 0;
    bool from_eyes = false;      // getAnchor: where "^" and what turns to face something begin - its feet, or its eyes
    double x = 0, y = 0, z = 0;  // where "~" is
    float yaw = 0, pitch = 0;    // where "^" points
    // CommandSigningContext: the line came as chat_command_signed, so what its message arguments say is said by the player who
    // typed it (player_chat: Commands::chat_message), and not for it (disguised_chat). Null: ANONYMOUS, of every other line.
    std::shared_ptr<const chat::SignedArguments> signing;
};

// One entity a selector named, as the game it is in knows it at that moment (server/commands/errand.hpp). What a
// command needs of somebody it is not about - where a teleport's destination stands, whom a message names - is
// here; what it is about is acted on where it is, found again by its slot.
struct Named {
    Uuid uuid{};
    u64 entity = 0;  // an entity::Handle, of that game
    u8 game = 0;     // the dimension it is in
    bool player = false;
    u32 slot = 0;   // its slot in that game's entity table
    u64 order = 0;  // a player: when it was put on the list of who is online (Player::listed_ns)
    double x = 0, y = 0, z = 0;
    float yaw = 0, pitch = 0;
    float eyes = 0;         // Entity.getEyeHeight
    u32 type = 0;           // its entity type
    std::string name;       // a player: its profile's name
    std::vector<u8> shown;  // Entity.getDisplayName, as it is sent
    // Of whom a line takes stacks (`/item ... from entity`): those that lie where it says, as Game::Slots::pack writes them. Of
    // whom it reads the data (`/data ... from entity`): the tag it saves as, type and payload.
    std::vector<u8> stacks;
    // Of whom a line reads the tags (`/tag ... list`), where that one is in another dimension: Entity.entityTags.
    std::vector<std::string> tags;
};
// Whom one selector of a line names.
struct NamedList {
    std::vector<Named> all;
};

struct Invocation;
// What the command came to: the int that the lambda behind vanilla's `.executes` returns. One that has nothing to return because
// it could not be done says so: Invocation::fail.
using Handler = i32 (*)(Invocation& in);

// What one of several games did of one line, for the one that has the run: it adds them up and says the one sentence there is
// about all of it (Game::say_parts), in the order of the dimensions.
struct Part {
    // Commands::feedback: how many it did it to, a number summed beside that, and what is said - of one by its name, of more by
    // their number (written as text::Text::kHole and kSumHole until all are known).
    bool counted = false, broadcast = true;
    u32 count = 0;
    i32 amount = 0;
    text::Text single, multiple;
    bool has_failed = false, has_none = false;  // what is said where nobody was counted, and where that sum is nought as well
    text::Text failed, none;
    // Invocation::success and fail, by the handler itself. What is wrong with the line is so in every game, and said once.
    std::vector<std::pair<text::Text, bool>> said;  // (`broadcast`)
    bool has_fault = false;
    text::Text fault;
};

// What is wrong with a command: CommandSyntaxException, on its way to who says it (CommandSourceStack.handleError).
using Fault = std::optional<text::Text>;

// One line being run: the arguments it gave, by the names of the registration.
struct Invocation {
    Game& game;
    const Source& source;
    void* user;              // what the registration passed along
    std::string_view input;  // the whole line, without the slash
    // The nodes the line went through, in order: a literal by its word, an argument by its name.
    struct Step {
        std::string_view name;
        const Value* value;  // null for a literal
    };
    std::span<const Step> steps;

    bool has(std::string_view name) const { return find(name) != nullptr; }  // a literal or an argument is there
    // The first of "a|b|c" that the line holds, as its index; -1 for none.
    i32 which(std::string_view alternatives) const;
    // The argument of that name (a literal may be called the same: "time query time").
    const Value* value(std::string_view name) const {
        for (const Step& s : steps)
            if (s.value && s.name == name) return s.value;
        return nullptr;
    }
    // By name; `or_else` for an optional argument that was left out.
    i32 integer(std::string_view name, i32 or_else = 0) const {
        const Value* v = value(name);
        return v ? v->integer : or_else;
    }
    double number(std::string_view name, double or_else = 0) const {
        const Value* v = value(name);
        return v ? v->number : or_else;
    }
    bool boolean(std::string_view name, bool or_else = false) const {
        const Value* v = value(name);
        return v ? v->flag : or_else;
    }
    std::string_view string(std::string_view name, std::string_view or_else = {}) const {
        const Value* v = value(name);
        return v ? std::string_view(v->text) : or_else;
    }

    // ---- the answer. Both are implemented by the game (server/commands/commands.cpp): it knows who
    // hears what (CommandSourceStack.sendSuccess / sendFailure).
    // `broadcast`: operators and the console are told too ("[Steve: Gave 1 [Stone] to Alex]").
    void success(const text::Text& message, bool broadcast = true);
    // ...put into words - `words()`, a Text - only where somebody hears it (sendSuccess takes a Supplier).
    template <class F>
        requires std::is_invocable_r_v<text::Text, F&>
    void success(F&& words, bool broadcast = true) {
        if (heard(broadcast)) success(words(), broadcast);
    }
    // Whether somebody is told that: a function's lines are run by who is silent, thousands of them a tick - whoever is called
    // for each asks this before it puts anything into words. Not so either where `sendCommandFeedback` is off.
    bool heard(bool broadcast = true) const;
    // The reason for returning 0. Returns 0, to be returned. (It is said when the command is over, behind what is told what it
    // came to: vanilla throws it.)
    i32 fail(const text::Text& message);
    // A command ends in a failure (vanilla's CommandSyntaxException) where it said one: what a command block counts
    // as no success.
    bool failed = false;
    // One of several that a line has forked into: what is wrong with it is told to nobody (CommandSourceStack.handleError).
    bool forked = false;
    // Somebody takes what the command comes to - `execute store`, `return run`, who adds up what a function did -: a handler
    // that would answer when a worker has found out does it here and now, however long that takes, as vanilla does (/locate).
    bool wanted = false;

    // ---- a line that is run for more than this game (server/commands/errand.hpp). `lists`: whom each of its selectors
    // names, everywhere - set, a selector is not asked of this game's entities again.
    std::vector<std::pair<const Selector*, const NamedList*>> lists;
    const NamedList* named_for(const Selector& sel) const {
        for (const auto& [which, list] : lists)
            if (which == &sel) return list;
        return nullptr;
    }
    // Several games do their part of the line, and this is where this one's is put. Null: the command is all this game's.
    Part* part = nullptr;
    // The stacks the line brings, found once for everybody (StacksThere) - or, of `/data`, the tags: a list of them, type and
    // payload.
    const std::vector<u8>* stacks = nullptr;
    // The entity the command is about is its source's, which is in another dimension: nothing was done here, and the command is
    // run there (Game::carry_out).
    bool away = false;
    // Nothing was done yet, and what it wanted to know is known by now (Tables::wait_for_maps): it is to be run once more.
    bool again = false;
    Fault fault = std::nullopt;  // what fail() was given, for who runs the line to say
    // Somebody follows the run (`/debug function`), and reads what is wrong of a source that is silent, too.
    bool traced = false;

  private:
    const Step* find(std::string_view name) const {
        for (const Step& s : steps)
            if (s.name == name) return &s;
        return nullptr;
    }
};

// What Registry::parse made of a line.
struct Parsed {
    Handler run = nullptr;  // null: `error` says why not
    void* user = nullptr;
    Error error;
    // The path taken. Values are owned here; `node` indexes Registry's nodes.
    struct Step {
        u32 node;
        bool has_value;
        Value value;
        u32 start = 0, end = 0;  // where the node stands in the line (StringRange)
    };
    std::vector<Step> steps;
    u32 last_node = 0;  // the node the reading ended at, the root if none was read
    bool any = false;   // at least one node was read
};

class Registry {
  public:
    Registry();

    // Adds one way of writing a command (the syntax is described at the top). False, with `err`
    // set, for a line that cannot be: a syntax error, an unknown type, a name already taken by
    // an argument of another type.
    bool add(std::string_view syntax, Level level, Handler run, void* user, std::string& err);
    // The same for the server's own commands: a line that cannot be is a bug.
    void add(std::string_view syntax, Level level, Handler run, void* user = nullptr);
    void expect(u32 nodes) { nodes_.reserve(nodes); }  // (about how many there will be: a word or an argument each)
    // `name` becomes another word for the command `target` (a node that redirects: "tp").
    bool alias(std::string_view name, std::string_view target, Level level);
    // The line `path` - written as add() takes it, without alternatives - goes on at `target`: a command's name,
    // or nothing for the root (CommandNode.redirect, fork). `how`: what that does to who runs what follows. A line may end there
    // as well if there is a `run`. False, with `err` set, for a path or a target that cannot be.
    bool redirect(std::string_view path, Level level, std::string_view target, Onward how, Handler run, std::string& err);
    void redirect(std::string_view path, Level level, std::string_view target, Onward how = {}, Handler run = nullptr);
    // The line `path`, without alternatives, is run by the run itself and by no handler: `return`, `function`.
    void end(std::string_view path, Level level, Stage what);
    // Takes a command out again, with everything under it (a plugin that is unloaded).
    bool remove(std::string_view name);

    // More parts than this a line may not have: each is a call inside of the one before it in vanilla, which ends with
    // "command.failed" at some thousands.
    static constexpr u32 kMostStages = 1024;

    // CommandDispatcher.parse + Commands.finishParsing: reads `line` (no slash) as a source of
    // permission `level` may. Either `run` is set, or `error` is what the source is to be told.
    void parse(std::string_view line, u8 level, Parsed& out) const;

    // The body of the `commands` packet (packet id included) for a source of this level:
    // Commands.sendCommands - only what it may use is in it.
    void encode_tree(u8 level, base::ByteBuf& out) const;
    // Counts every change of the tree: whoever caches encode_tree() compares it.
    u32 version() const { return version_; }

    // CommandDispatcher.getSmartUsage for the node a (partial) line ends at: one line per child.
    // False if the line names no command the source may use.
    bool usage(std::string_view line, u8 level, std::vector<std::string>& out) const;

    // (Good for as long as version() is what it was.)
    std::string_view node_name(u32 node) const { return nodes_[node].name; }
    // What stands behind this node is a line of its own: `run`, a stage. (An alias goes on elsewhere as well, but is only another
    // word for that command, and the first of its line.)
    bool goes_on(u32 node) const {
        const Node& n = nodes_[node];
        return n.redirect == 0 || (n.redirect != kNone && n.onward.stage != Stage::kNothing);
    }
    // ...and any command may stand there (CommandContextBuilder.getRootNode is the dispatcher's root).
    bool goes_to_root(u32 node) const { return nodes_[node].redirect == 0; }
    const Onward& onward(u32 node) const { return nodes_[node].onward; }
    // The node a path of words leads to from the root ("execute"; "execute in dimension"), kNone for none.
    u32 find(std::string_view path) const;

    // The packs whose loot tables, predicates, modifiers and numbers a line may name, wherever they are held: another version of
    // them takes that place with a reload. None: the jar's alone. `may`: who reads packs, and has the lines in them read here,
    // pays for what is gone through of that loot (LootValidation).
    void names_of(const std::shared_ptr<const packs::Library>* packs, packs::Allowance* may = nullptr);

    // ---- suggestions (CommandDispatcher.getCompletionSuggestions). A client completes most of
    // a line by itself; for the arguments the tree marks minecraft:ask_server it asks, and is
    // answered with what every node that could stand at the end of the line offers.
    // What such an argument is asked: its type, the steps of the line before it, and what is
    // typed where it would stand (lower case).
    struct Asked {
        Type type;
        const std::vector<Parsed::Step>& steps;
        std::string_view typed;
        std::string_view list{};  // "=@banned": which list of the game's; what is typed is held against each of its texts here
    };
    // Appends the identifiers the argument offers ("minecraft:day"); of an objective, a score holder: the names there are.
    using Ask = void (*)(void* ctx, const Asked& asked, std::vector<std::string>& out);
    struct Suggestions {
        u32 start = 0, length = 0;       // the part of the line every text would replace, in bytes
        std::vector<std::string> texts;  // sorted, each one once
        std::vector<std::string> tips;   // ...and what is said of each (a translation's key), or nothing; empty: of none
    };
    void suggest(std::string_view line, u8 level, Ask ask, void* ctx, Suggestions& out) const;

  private:
    const std::shared_ptr<const packs::Library>* packs_ = nullptr;
    // Of the loot with a name that lines have named: whether it may be, and in what. It is found out as lines are read, so it is
    // one thread's: a copy of a registry - each game has one of its own (Game::init_commands) - knows nothing yet.
    struct OwnKnownLoot {
        std::unique_ptr<KnownLoot> its;
        explicit OwnKnownLoot(packs::Allowance* may = nullptr);
        OwnKnownLoot(const OwnKnownLoot&) : OwnKnownLoot() {}
        OwnKnownLoot& operator=(const OwnKnownLoot& other) { return this == &other ? *this : *this = OwnKnownLoot(); }
        OwnKnownLoot(OwnKnownLoot&&) noexcept;
        OwnKnownLoot& operator=(OwnKnownLoot&&) noexcept;
        ~OwnKnownLoot();
    };
    OwnKnownLoot known_loot_;

    struct Node {
        enum Kind : u8 { kRoot, kLiteral, kArgument } kind = kRoot;
        Type type{};
        bool bounded_min = false, bounded_max = false;
        u8 level = kAll;
        u8 context = 0;  // its number in minecraft:context_key_set, of a type that has one (context_of)
        double min = 0, max = 0;
        std::string name;
        std::vector<std::string> offers;  // "=a|b": what is suggested in place of the type's own
        Handler run = nullptr;
        void* user = nullptr;
        u32 redirect = kNone;
        Onward onward;
        std::vector<u32> children;
        // Of each of those the first eight letters of its name: the root has a hundred, and whoever reads a line looks for one
        // word among them (parse_nodes).
        std::vector<u64> heads;
    };
    static u64 head_of(std::string_view name) {
        u64 head = 0;
        if (!name.empty()) std::memcpy(&head, name.data(), std::min(name.size(), sizeof head));
        return head;
    }
    void enter_child(u32 parent, u32 id) {
        nodes_[parent].children.push_back(id);
        nodes_[parent].heads.push_back(head_of(nodes_[id].name));
    }
    struct Reading;

    u32 child(u32 parent, const Node& like, std::string& err);
    bool parse_argument(const Node& n, std::string_view line, u32& cursor, u8 level, Value& out, Error& err) const;
    bool validated(const Node& n, const Value& v, LootLine& line, Error& err) const;
    void parse_nodes(u32 node, std::string_view line, u32 cursor, u8 level, Reading&& so_far, Reading& out) const;
    void read_on(std::string_view line, u8 level, Reading& reading) const;
    std::string smart_usage(u32 node, u8 level, bool optional, bool deep) const;
    std::string usage_text(u32 node) const;

    std::vector<Node> nodes_;  // [0] is the root; removed nodes stay, unreachable
    u32 version_ = 0;
};

// CommandSyntaxException.getMessage: what is wrong with a line, and where, in one.
std::string error_text(const Error& error, std::string_view line);
// The line with the error marked, as vanilla shows it under a syntax error: the last ten
// characters before the cursor, what follows underlined, "<--[HERE]".
text::Text error_context(std::string_view line, i32 cursor);

// ---- the parsers by themselves (server/commands/command_args.cpp), for tests and for whoever reads a
// value outside a command. Each reads from line[cursor], moves the cursor, and returns false
// with `err` set as vanilla's parser throws.
bool parse_coordinates(std::string_view line, u32& cursor, Type type, Coordinates& out, Error& err);
// LocalCoordinates.apply: where "^1 ^2 ^3" is of who stands at `from` and looks along these angles - to the left, up, ahead -, in
// floats and off vanilla's table of sines.
void local_position(const double (&from)[3], float yaw, float pitch, const Coordinates& c, double out[3]);
bool parse_selector(std::string_view line, u32& cursor, Type type, bool allow_selectors, Selector& out, Error& err);
bool parse_block(std::string_view line, u32& cursor, bool predicate, BlockArg& out, Error& err);
bool parse_item(std::string_view line, u32& cursor, bool predicate, ItemArg& out, Error& err);
bool parse_item_predicate(std::string_view line, u32& cursor, ItemArg& out, Error& err);
// ScoreHolderArgument.parse. `text`: what stands there, "@" for a selector. What is neither "*" nor begins with a '#' is read
// as a selector too: a name, a UUID.
bool parse_score_holder(std::string_view line, u32& cursor, bool multiple, bool allow_selectors, std::string& text, Selector& out,
                        Error& err);
// EntitySelectorParser.fillSuggestions: what could stand in line[from ..], a selector or a name. `names(where)`: who is to be
// offered there is the caller's to say; `offer(where, text, tip)`.
void suggest_selector(std::string_view line, u32 from, bool allow_selectors, const std::function<void(u32)>& names,
                      const std::function<void(u32, std::string_view, std::string_view)>& offer);
// MinMaxBounds.Ints.fromReader, UuidArgument.parse.
bool parse_int_range(std::string_view line, u32& cursor, Range& out, Error& err);
bool parse_float_range(std::string_view line, u32& cursor, Range& out, Error& err);  // ...and of MinMaxBounds.Doubles
bool parse_uuid_argument(std::string_view line, u32& cursor, Uuid& out, Error& err);
// NbtPathArgument.parse: up to the next space.
bool parse_nbt_path(std::string_view line, u32& cursor, nbt::Path& out, Error& err);
// SlotSourceArgument.parse (`name`: that of the slots, if they were named), and ResourceOrIdArgument.parse of the five registries
// of loot. `packs`: whose names there are beside the jar's; null: none.
bool parse_slot_source(std::string_view line, u32& cursor, const packs::Library* packs, std::string& name,
                       std::shared_ptr<const SlotSource>& out, Error& err);
bool parse_loot(std::string_view line, u32& cursor, const packs::Library* packs, Type type, Value& out, Error& err);
bool parse_slot(std::string_view line, u32& cursor, i32& slot, Error& err);
// ParticleArgument.parse: the type, and all of it as a packet has it. ResourceOrIdArgument.dialog's: the id of one of the
// registry, or -1 and one as a tag (item::inline_dialog_from_nbt).
bool parse_particle(std::string_view line, u32& cursor, i32& type, std::vector<u8>& wire, Error& err);
bool parse_dialog(std::string_view line, u32& cursor, i32& id, std::vector<u8>& written, Error& err);
// ResourceOrIdArgument.feature's: the name, and its row of the features' table.
bool parse_feature(std::string_view line, u32& cursor, std::string& name, i32& row, Error& err);
// TagParser.parseAsArgument / parseCompoundAsArgument, the tag appended to `out`.
bool parse_nbt(std::string_view line, u32& cursor, bool compound, std::vector<u8>& out, Error& err);

// SharedSuggestionProvider.filterResources: does what is typed (lower case) lead to this
// identifier? With a ':' in it, it must begin the identifier or a part of it (after '.', '_' or
// '/'); without one, the namespace or the path.
bool suggests_resource(std::string_view typed, std::string_view id);
// ...suggest(Iterable<String>, ...): to this word, which is no identifier?
bool suggests_word(std::string_view typed, std::string_view word);

// The members of a tag of the registry ("minecraft:block", "#minecraft:logs" without the '#'),
// as the ids the client was sent (update_tags). False if there is no such tag.
bool tag_members(std::string_view registry, std::string_view tag, std::vector<u16>& out);
// The tags there are of it, by their names.
void each_tag(std::string_view registry, const std::function<void(std::string_view)>& fn);

}  // namespace cmd
}  // namespace server
