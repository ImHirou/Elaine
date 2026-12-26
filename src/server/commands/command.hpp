// SPDX-License-Identifier: GPL-3.0-or-later
// Commands: the tree every "/..." line is read against, and how one is added to it.
//
// The tree and its reading are Brigadier's (com.mojang.brigadier 1.3.11, as vanilla 26.3 ships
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
//     <name:type>         an argument; types below (Type), numbers take bounds: int(1), float(0,2)
//     <name:type=a|b>     ...that the server suggests these words for, whatever its type would
//                         (vanilla's `.suggests(...)` over a fixed list: "tick rate" offers 20)
//     <name:type=@list>   ...or the texts of a list the game has at that moment ("pardon" offers who
//                         is banned): it is asked for them by that name (Registry::Asked::list)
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
//     i32 give(cmd::Invocation& in);   // > 0: how often it worked; 0: it failed (in.fail(...))
//
// It reads what was typed by name (in.integer("count"), in.has("hollow")), asks the game for
// what a name stands for once the line runs (Game::select: "@e[type=item]" is whoever matches
// *now*), and answers through in.success / in.fail. This is the whole surface a plugin needs:
// a Lua plugin's command will be the same registration with one C trampoline as the handler
// and the script's function as `user`.
//
// Everything here is a cold path - a line a person typed, rate-limited per player
// (Game::on_chat_command) - and allocates as it pleases. Tick thread only.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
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
struct LootCondition;  // server/items/loot_context.hpp
struct LootNumber;     // ...
namespace packs {
struct Library;  // server/packs/library.hpp
}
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
    kVec2,               // vec2: x and z, as vec3 has them (c[1]: the source's own height)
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
    kMobEffect,          // mob_effect: an effect (minecraft:mob_effect), its id in `integer`
    kSwingAnimation,     // swing_animation: none, whack or stab - SwingAnimationType, its network id in `integer`
    // structure: a structure or "#" and a tag of them (ResourceOrTagKeyArgument over minecraft:worldgen/structure):
    // the identifier in `text`, `flag` for a tag. Whether there is one of that name is the command's to say;
    // the server suggests them (a client has no list of structures).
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
    // recipe: the id of a recipe (ResourceKeyArgument over minecraft:recipe): an identifier as it is read - whether there is one
    // of that name that can be learnt is asked when the line runs. The server suggests them (a client has no list of recipes).
    kRecipe,
    // advancement: the identifier of an advancement (ResourceKeyArgument over minecraft:advancement): whether there is one of
    // that name is the command's to say, and the server suggests them, as a structure's. criterion: the rest of the line; the
    // server suggests the criteria of the advancement the line names.
    kAdvancement,
    kCriterion,
    // ---- what a command shows (server/commands/shown.hpp)
    kParticle,    // particle: a particle and its options - dust{color:[1,0,0],scale:2}: its type in `integer`, all of it in `tag`
                  // as a packet has it (server::Particle::wire)
    kDialog,      // dialog: the name of one of minecraft:dialog, its id in `integer` - or one written out, which is `tag`, and -1
    kPostEffect,  // post_effect: an identifier the client completes from the shaders it has
    kVec3Exact,   // vec3_exact: a vec3 whose whole numbers are those numbers (Vec3Argument.vec3(false)): `coords`
    // ---- the land's (server/commands/land.hpp)
    kColumnPos,  // column_pos: x and z, whole numbers or "~" and what is added (ColumnPosArgument); as vec2 has them in `coords`
    kBiome,      // biome: a biome (ResourceArgument over minecraft:worldgen/biome), its id in `integer`
    // feature: a feature by its name (ResourceOrIdArgument over minecraft:worldgen/feature), its row in `integer`. (One that is
    // written out as SNBT is refused.)
    kFeature,
    // structure_key, template_pool, template: the name of a structure, a template pool, a template. Whether there is one of that
    // name is the command's to say; the server suggests them.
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
};
inline constexpr std::string_view kTemplateRotations[] = {"none", "clockwise_90", "180", "counterclockwise_90"};
inline constexpr std::string_view kTemplateMirrors[] = {"none", "left_right", "front_back"};

inline constexpr std::string_view kOperations[] = {"=", "+=", "-=", "*=", "/=", "%=", "<", ">", "><"};

// What a node that redirects does to the line that follows it (Brigadier's redirect and its modifier): the
// game's to act on, before the command at the end of the chain runs (Game::run_command).
enum Chain : u8 {
    kChainNone,  // an alias: another word for the node it redirects to
    kChainRun,   // `execute run`: what follows is a command of its own, read from the root
    kChainIn,    // `execute in <dimension>`: ...in that dimension (CommandSourceStack.withLevel)
};

// "~1": relative to where the source is; "^1": along where it looks (all three or none).
struct Coordinate {
    double value = 0;
    bool relative = false;
};
struct Coordinates {
    Coordinate c[3];     // x y z, or left up forwards - or yaw, pitch
    bool local = false;  // "^ ^ ^"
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
    // Whoever has those, sorted, where that was asked before: a line that waits for other dimensions is about who had them when
    // it was typed (Game::run_line). Null: it is asked of the scoreboard as it is.
    std::shared_ptr<const std::vector<std::string>> scored = nullptr;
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
    // ERROR_UNKNOWN_SELECTOR_TYPE, after which a message takes its '@' as text.
    enum Kind : u8 { kOther, kNoSelectorType } kind = kOther;
};

class Listener;

// Who runs a command: CommandSourceStack.
struct Source {
    u32 player = kNone;  // index of the player; kNone: the console
    // ...and it was a player, who has gone since the line was typed (Game::Gate::still_may): told as the console is, and the
    // operators read of it as of any player's.
    bool was_player = false;
    u64 entity = 0;   // entity::Handle of that player, or of the cart (below); 0 for the console
    u8 level = kAll;  // its permission level
    // CommandSourceStack.getLevel, by the dimension's index: the game the line is read in - until an
    // `execute in` says another (Game::run_command), which is then where "here" is while its entity is not.
    u8 dimension = 0;
    double x = 0, y = 0, z = 0;  // where "~" is
    float yaw = 0, pitch = 0;    // where "^" points
    std::string name;            // getTextName(): the player's name, "Server", "Rcon"
    // CommandSigningContext: the line came as chat_command_signed, so what its message arguments say its player says
    // (player_chat: Commands::chat_message), and nobody for it (disguised_chat). Null: ANONYMOUS, of every other line.
    std::shared_ptr<const chat::SignedArguments> signing;
    // CommandSource.NULL: nobody hears what the command answers (a sign's click command).
    bool silent = false;
    // A command block that runs the line (BaseCommandBlock.createCommandSourceStack): its Gadget, where it stands -
    // what it is told goes into its LastOutput (CloseableCommandBlockSource). kNone: no command block.
    u32 block = kNone;
    i32 block_x = 0, block_y = 0, block_z = 0;
    // ...or a cart with a command block (MinecartCommandBlock): `block` is its slot, `entity` who runs the line.
    bool cart = false;
    // The game its player, its block, the console is of - the one that carries out what it is answered
    // (Game::command_success): the dimension's index, kHere for the game that has it at hand. A source that
    // travels with its line (server/commands/errand.hpp) names it, and then says who it is without being looked up:
    // its player's UUID, or its cart's, and its name as it is shown (CommandSourceStack.getDisplayName).
    static constexpr u8 kHere = 0xFF;
    u8 home = kHere;
    Uuid uuid{};
    std::vector<u8> shown;
    // RconConsoleSource: a console that is told what its line came to, and the log is not. It is handed on when the last copy of
    // this source has gone (server/commands/listener.hpp): none is kept for longer than its line may still say something.
    std::shared_ptr<Listener> listener;
};

// One entity a selector named, as the game it is in knows it at that moment (server/commands/errand.hpp). What a
// command needs of somebody it is not about - where a teleport's destination stands, whom a message names - is
// here; what it is about is acted on where it is, found again by its slot.
struct Named {
    Uuid uuid{};
    u8 game = 0;  // the dimension it is in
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
// > 0: success, and how much of it; 0: nothing was done - say why with Invocation::fail.
using Handler = i32 (*)(Invocation& in);

// One line being run: the arguments it gave, by the names of the registration.
struct Invocation {
    Game& game;
    const Source& source;
    void* user;              // what the registration passed along
    std::string_view input;  // the whole line, without the slash
    // The nodes the line went through, in order: a literal by its word, an argument by its name.
    struct Step {
        std::string name;
        const Value* value;  // null for a literal
    };
    std::vector<Step> steps;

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
    // Somebody would be told that: for a message that costs something to make (vanilla's sendSuccess takes a Supplier). Not so in
    // a function, or where `sendCommandFeedback` is off.
    bool heard(bool broadcast) const;
    // The reason for returning 0. Returns 0, to be returned.
    i32 fail(const text::Text& message);
    // A command ends in a failure (vanilla's CommandSyntaxException) where it said one: what a command block counts
    // as no success.
    bool failed = false;
    // Somebody takes what the command comes to - `execute store`, `return run`, who adds up what a function did -: a handler
    // that would answer when a worker has found out does it here and now, however long that takes, as vanilla does (/locate).
    bool wanted = false;

    // ---- a line that is run for more than this game (server/commands/errand.hpp). `lists`: whom each of its selectors
    // names, everywhere - set, a selector is not asked of this game's entities again. kWhole: this run says what
    // it did. kVoice: it says it when `counts` other games have told how many they did it to. kQuiet: another game
    // says it, and is told this one's count.
    enum Share : u8 { kWhole, kVoice, kQuiet };
    std::vector<std::pair<const Selector*, const NamedList*>> lists;
    const NamedList* named_for(const Selector& sel) const {
        for (const auto& [which, list] : lists)
            if (which == &sel) return list;
        return nullptr;
    }
    u8 share = kWhole;
    u8 voice = 0, counts = 0;  // (the dimension of the voice)
    u8 errand_from = 0;
    u32 errand_id = 0;
    bool reported = false;  // what was counted has been said, or is kept until it can be
    // The stacks the line brings, where it is run by a game that cannot look for them itself (Errand::stacks) - or, of `/data`,
    // the tags: a list of them, type and payload.
    const std::vector<u8>* stacks = nullptr;
    // The entity the command is about is its source's, which is in another dimension: nothing was done here,
    // and the line goes there (Game::run_line).
    bool away = false;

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
    // `name` becomes another word for the command `target` (a node that redirects: "tp").
    bool alias(std::string_view name, std::string_view target, Level level);
    // The line `path` - written as add() takes it, without alternatives - goes on at `target`: a command's name,
    // or nothing for the root (CommandNode.redirect). `chain`: what that does to what follows. Its last node
    // runs nothing by itself. False, with `err` set, for a path or a target that cannot be.
    bool redirect(std::string_view path, Level level, std::string_view target, Chain chain, std::string& err);
    void redirect(std::string_view path, Level level, std::string_view target, Chain chain);
    // Takes a command out again, with everything under it (a plugin that is unloaded).
    bool remove(std::string_view name);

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

    std::string_view node_name(u32 node) const { return nodes_[node].name; }
    Chain chain(u32 node) const { return nodes_[node].chain; }
    // Where a line that ends at `node` goes on: the node it redirects to, or itself.
    u32 continues_at(u32 node) const { return nodes_[node].redirect == kNone ? node : nodes_[node].redirect; }
    // The node a path of words leads to from the root ("execute"; "execute in dimension"), kNone for none.
    u32 find(std::string_view path) const;

    // The packs whose loot tables, predicates, modifiers and numbers a line may name, wherever they are held: another version of
    // them takes that place with a reload. None: the jar's alone.
    void names_of(const std::shared_ptr<const packs::Library>* packs) { packs_ = packs; }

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

    struct Node {
        enum Kind : u8 { kRoot, kLiteral, kArgument } kind = kRoot;
        Type type{};
        bool bounded_min = false, bounded_max = false;
        u8 level = kAll;
        double min = 0, max = 0;
        std::string name;
        std::vector<std::string> offers;  // "=a|b": what the server suggests in place of the type's own
        Handler run = nullptr;
        void* user = nullptr;
        u32 redirect = kNone;
        Chain chain = kChainNone;
        std::vector<u32> children;
    };
    struct Reading;

    u32 child(u32 parent, const Node& like, std::string& err);
    bool parse_argument(const Node& n, std::string_view line, u32& cursor, u8 level, Value& out, Error& err) const;
    void parse_nodes(u32 node, std::string_view line, u32 cursor, u8 level, const Reading& so_far, Reading& out) const;
    std::string smart_usage(u32 node, u8 level, bool optional, bool deep) const;
    std::string usage_text(u32 node) const;

    std::vector<Node> nodes_;  // [0] is the root; removed nodes stay, unreachable
    u32 version_ = 0;
};

// The line with the error marked, as vanilla shows it under a syntax error: the last ten
// characters before the cursor, what follows underlined, "<--[HERE]".
text::Text error_context(std::string_view line, i32 cursor);

// ---- the parsers by themselves (server/commands/command_args.cpp), for tests and for whoever reads a
// value outside a command. Each reads from line[cursor], moves the cursor, and returns false
// with `err` set as vanilla's parser throws.
bool parse_coordinates(std::string_view line, u32& cursor, Type type, Coordinates& out, Error& err);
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
