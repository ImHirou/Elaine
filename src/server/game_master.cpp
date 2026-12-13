// SPDX-License-Identifier: GPL-3.0-or-later
// The blocks of a game master (GameMasterBlock): the jigsaw, the structure block, the test block and the test instance
// block - what a map maker marks out structures and tests with. Each is a block entity that holds a few names and
// numbers, a screen that its client opens by itself - for a player in creative mode with the permission of a game
// master (Player.canUseGameMasterBlocks) - and a packet that screen sends back.
//
// From the 26.3 jar, each function names the method it follows: JigsawBlock (getStateForPlacement, useWithoutItem),
// JigsawBlockEntity (loadAdditional, saveAdditional), StructureBlock (useWithoutItem, setPlacedBy, neighborChanged),
// StructureBlockEntity (loadAdditional, saveAdditional, setStructureName, usedBy, createdBy, setMode, detectSize,
// getEnclosingBoundingBox, saveStructure, isStructureLoadable), TestBlock (getStateForPlacement, useWithoutItem, tick,
// neighborChanged, ownSignal), TestBlockEntity (loadAdditional, saveAdditional, setMode, reset, trigger, log),
// TestInstanceBlock (useWithoutItem), TestInstanceBlockEntity (Data.CODEC, ErrorMarker.CODEC, loadAdditional,
// saveAdditional, resetTest, removeBarriers, processStructureBoundary, saveTest, exportTest, runTest),
// ServerGamePacketListenerImpl (handleSetJigsawBlock, handleSetStructureBlock, handleSetTestBlock,
// handleTestInstanceBlockAction), FunctionGameTestInstance.describe.
//
// What each saves is its Gadget's kept tag, the entries in the order its class writes them, as its loadAdditional
// left them (a name that is no identifier is the default, a number out of range is held to it). A block entity that
// was never given a tag has none kept: what it is then is what its constructor made of its block's state. The test
// block's `powered` - which its signal asks - is the Gadget's value (bit 0), with `triggered` beside it (bit 1),
// which nobody saves.
//
// What is NOT here (the user's call, 2026-12-13): structures - a structure block saves none, loads none and unloads
// none (it says it could not save, or that the structure is not there), a test instance block places none, saves
// none and exports none; tests - nothing runs one (a test instance block that is asked to says its structure is not
// there); the jigsaw's "generate" (jigsaw_generate is not read).
#include "base/log.hpp"
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/redstone.hpp"
#include "text/component.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
using redstone::step;

namespace {

enum : u32 { kSave, kLoad, kCorner, kData };                           // StructureMode
enum : u32 { kStart, kLog, kFail, kAccept };                           // TestBlockMode
enum : u32 { kCleared, kRunning, kFinished };                          // TestInstanceBlockEntity.Status
enum : u32 { kInit, kQuery, kSet, kReset, kSaveTest, kExport, kRun };  // ...BlockActionPacket.Action
enum : u32 { kUpdateData, kSaveArea, kLoadArea, kScanArea };           // StructureBlockEntity.UpdateType
// ExtraCodecs.legacyEnum: the constant's name, as Enum.name writes it.
constexpr std::string_view kStructureModes[4] = {"SAVE", "LOAD", "CORNER", "DATA"};
constexpr std::string_view kRotations[4] = {"NONE", "CLOCKWISE_90", "CLOCKWISE_180", "COUNTERCLOCKWISE_90"};
constexpr std::string_view kMirrors[3] = {"NONE", "LEFT_RIGHT", "FRONT_BACK"};
// StringRepresentable.fromEnum: the serialized name.
constexpr std::string_view kRotationNames[4] = {"none", "clockwise_90", "180", "counterclockwise_90"};
constexpr std::string_view kTestModes[4] = {"start", "log", "fail", "accept"};
constexpr std::string_view kStatuses[3] = {"cleared", "running", "finished"};
constexpr std::string_view kJoints[2] = {"rollable", "aligned"};
constexpr i32 kScanRange = 80;  // StructureBlockEntity.SCAN_CORNER_BLOCKS_RANGE
constexpr u32 kTestPowered = 1, kTestTriggered = 2;

template <usize N>
i32 index_of(const std::string_view (&names)[N], std::string_view s) {
    for (usize i = 0; i < N; ++i)
        if (names[i] == s) return static_cast<i32>(i);
    return -1;
}
u32 mode_of(BlockState s) { return s - world::block_info_of(s).first_state; }  // (the one property of the two)

// The canonical spelling of an identifier (Identifier.toString), or "" for what is none.
std::string identifier_or(std::string_view s, std::string_view fallback) {
    Identifier id;
    if (!parse_identifier(s, id)) return std::string(fallback);
    std::string out(id.ns);
    out += ':';
    out += id.path;
    return out;
}

// TagValueInput's getters: a number of any kind, a string, as vanilla's would take it.
i32 int_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_int() : fallback;
}
bool bool_or(nbt::Tag in, std::string_view key, bool fallback) {  // getBooleanOr: NumericTag.byteValue() != 0
    const nbt::Tag t = in.get(key);
    return t.numeric() ? static_cast<u8>(t.as_long()) != 0 : fallback;
}
std::string_view str_or(nbt::Tag in, std::string_view key, std::string_view fallback) {
    const nbt::Tag t = in.get(key);
    return t.type == nbt::kString ? t.str() : fallback;
}

// Vec3i.CODEC / BlockPos.CODEC: three ints - an array of them, or a list.
bool three_ints(nbt::Tag t, i32 out[3]) {
    if (!t.collection() || t.size() != 3) return false;
    u32 i = 0;
    for (const nbt::Tag e : t.elements()) {
        if (!e.numeric()) return false;
        out[i++] = e.as_int();
    }
    return true;
}

const gen::test_instance::Test* find_test(std::string_view key) {
    for (const gen::test_instance::Test& t : gen::test_instance::kTests)
        if (key == t.name) return &t;
    return nullptr;
}

// GameTestInstance.descriptionRow: "<key>: <value>" (the value blue), and a line's end.
text::Text row(std::string_view key, text::Text value) {
    return std::move(text::Text::translatable(key).arg(std::move(value.color(text::Color::kBlue)))).append("\n");
}
text::Text row(std::string_view key, std::string_view value) { return row(key, text::Text::literal(value)); }

// FunctionGameTestInstance.describe: its type, its function, then GameTestInstance.describeInfo - its structure, its
// batch (the environment) and its dimension - each a row appended to the one before it, as vanilla builds it.
text::Text describe(const gen::test_instance::Test& t) {
    text::Text info = row("test_instance.description.structure", t.structure);
    info.append(row("test_instance.description.batch", t.environment));
    info.append(row("test_instance.description.dimension", t.dimension));
    text::Text out = row("test_instance.description.type", text::Text::translatable("test_instance.type.function"));
    out.append(row("test_instance.description.function", t.function));
    out.append(std::move(info));
    return out;
}

}  // namespace

// Player.canUseGameMasterBlocks: in creative mode, with the permission of a game master (Permissions.COMMANDS_GAMEMASTER).
bool Game::game_master(u32 pi) const {
    return players_[pi].level >= 2 && (players_[pi].abilities().flags & Abilities::kInstabuild);
}

// ---------------------------------------------------------------------------- what each keeps

// What the block entity at `pos` saves of its own (saveAdditional), into `w`: its kept entries - or, of one that was
// never given a tag, what its constructor made of `state`. (`components` is not among them.)
void Game::write_game_master(u32 kind, const Gadget& g, BlockState state, nbt::Writer& w) const {
    nbt::Doc doc;
    nbt::Tag kept{};
    if (g.keep != kNone && doc.parse(opaque_[g.keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        kept = doc.root();
    if (kept) {
        for (const nbt::Tag t : kept.entries()) {
            const std::string_view name = t.name();
            if (name == "components") continue;
            w.put_raw(name, t.type, t.bytes());
            // (the test block's `powered` is the Gadget's: after its message)
            if (kind == block_kind::kTestBlock && name == "message") w.put_byte("powered", (g.value & kTestPowered) ? 1 : 0);
        }
        return;
    }
    write_game_master_defaults(kind, g.value, state, w);
}

// ...of one that was never given a tag: what its constructor made of its block's `state`.
void Game::write_game_master_defaults(u32 kind, i32 value, BlockState state, nbt::Writer& w) {
    switch (kind) {
        case block_kind::kJigsaw:  // the JigsawBlockEntity constructor
            w.put_string("name", "minecraft:empty");
            w.put_string("target", "minecraft:empty");
            w.put_string("pool", "minecraft:empty");
            w.put_string("final_state", "minecraft:air");
            w.put_string("joint", kJoints[0]);
            w.put_int("placement_priority", 0);
            w.put_int("selection_priority", 0);
            break;
        case block_kind::kStructureBlock:  // the StructureBlockEntity constructor: its mode is its block's
            w.put_string("name", "");
            w.put_string("author", "");
            w.put_string("metadata", "");
            w.put_int("posX", 0), w.put_int("posY", 1), w.put_int("posZ", 0);
            w.put_int("sizeX", 0), w.put_int("sizeY", 0), w.put_int("sizeZ", 0);
            w.put_string("rotation", kRotations[0]);
            w.put_string("mirror", kMirrors[0]);
            w.put_string("mode", kStructureModes[mode_of(state) & 3]);
            w.put_byte("ignoreEntities", 1);
            w.put_byte("strict", 0);
            w.put_byte("powered", 0);
            w.put_byte("showair", 0);
            w.put_byte("showboundingbox", 1);
            w.put_float("integrity", 1.0f);
            w.put_long("seed", 0);
            break;
        case block_kind::kTestBlock:  // the TestBlockEntity constructor: its mode is its block's
            w.put_string("mode", kTestModes[mode_of(state) & 3]);
            w.put_string("message", "");
            w.put_byte("powered", (value & kTestPowered) ? 1 : 0);
            break;
        default: {  // TestInstanceBlockEntity: a Data of nothing, no errors
            w.begin_compound("data");
            const i32 zero[3] = {0, 0, 0};
            w.put_int_array("size", zero);
            w.put_string("rotation", kRotationNames[0]);
            w.put_byte("ignore_entities", 0);
            w.put_string("status", kStatuses[kCleared]);
            w.end_compound();
            break;
        }
    }
}

// loadAdditional, of a tag: the entries its saveAdditional would write after it, into `w` - false where the tag holds
// a text this server does not read (the error of a test instance). `old`: what the block entity was before, of
// whose fields a loadAdditional leaves those the tag does not name (a test instance's data).
bool Game::read_game_master(u32 kind, nbt::Tag in, BlockState state, nbt::Tag old, nbt::Writer& w) {
    switch (kind) {
        case block_kind::kJigsaw: {
            // "input.read(name, Identifier.CODEC).orElse(EMPTY_ID)": what is no identifier is the default.
            const auto id = [&](std::string_view key, std::string_view fallback) {
                const nbt::Tag t = in.get(key);
                return t.type == nbt::kString ? identifier_or(t.str(), fallback) : std::string(fallback);
            };
            w.put_string_raw("name", id("name", "minecraft:empty"));
            w.put_string_raw("target", id("target", "minecraft:empty"));
            w.put_string_raw("pool", id("pool", "minecraft:empty"));
            w.put_string_raw("final_state", str_or(in, "final_state", "minecraft:air"));
            // "orElseGet(() -> StructureTemplate.getDefaultJointType(getBlockState()))": aligned when it faces a side.
            const i32 joint = index_of(kJoints, str_or(in, "joint", ""));
            const u32 front = mode_of(state) < 8 ? 0 : 1;  // (orientation: the first eight face down or up)
            w.put_string("joint", kJoints[joint >= 0 ? static_cast<u32>(joint) : front]);
            w.put_int("placement_priority", int_or(in, "placement_priority", 0));
            w.put_int("selection_priority", int_or(in, "selection_priority", 0));
            return true;
        }
        case block_kind::kStructureBlock: {
            // setStructureName(String): none for "", and for what Identifier.tryParse does not take.
            const std::string_view name = str_or(in, "name", "");
            w.put_string_raw("name", name.empty() ? std::string() : identifier_or(name, ""));
            w.put_string_raw("author", str_or(in, "author", ""));
            w.put_string_raw("metadata", str_or(in, "metadata", ""));
            w.put_int("posX", std::clamp(int_or(in, "posX", 0), -48, 48));
            w.put_int("posY", std::clamp(int_or(in, "posY", 1), -48, 48));
            w.put_int("posZ", std::clamp(int_or(in, "posZ", 0), -48, 48));
            w.put_int("sizeX", std::clamp(int_or(in, "sizeX", 0), 0, 48));
            w.put_int("sizeY", std::clamp(int_or(in, "sizeY", 0), 0, 48));
            w.put_int("sizeZ", std::clamp(int_or(in, "sizeZ", 0), 0, 48));
            const i32 rotation = index_of(kRotations, str_or(in, "rotation", "")),
                      mirror = index_of(kMirrors, str_or(in, "mirror", ""));
            const i32 mode = index_of(kStructureModes, str_or(in, "mode", ""));
            w.put_string("rotation", kRotations[rotation >= 0 ? rotation : 0]);
            w.put_string("mirror", kMirrors[mirror >= 0 ? mirror : 0]);
            w.put_string("mode", kStructureModes[mode >= 0 ? mode : kData]);
            w.put_byte("ignoreEntities", bool_or(in, "ignoreEntities", true));
            w.put_byte("strict", bool_or(in, "strict", false));
            w.put_byte("powered", bool_or(in, "powered", false));
            w.put_byte("showair", bool_or(in, "showair", false));
            w.put_byte("showboundingbox", bool_or(in, "showboundingbox", true));
            const nbt::Tag integrity = in.get("integrity");
            w.put_float("integrity", integrity.numeric() ? static_cast<float>(integrity.as_double()) : 1.0f);
            const nbt::Tag seed = in.get("seed");
            w.put_long("seed", seed.numeric() ? seed.as_long() : 0);
            return true;
        }
        case block_kind::kTestBlock: {  // (`powered` is the Gadget's: load_game_master)
            const i32 mode = index_of(kTestModes, str_or(in, "mode", ""));
            w.put_string("mode", kTestModes[mode >= 0 ? mode : kFail]);
            w.put_string_raw("message", str_or(in, "message", ""));
            return true;
        }
        default: break;
    }
    // TestInstanceBlockEntity: "input.read("data", Data.CODEC).ifPresent(this::set)" - a data that does not decode
    // leaves the one it had; the errors are those of the tag, or none.
    const auto read_data = [&](nbt::Tag data, base::ByteBuf& out, bool& unsupported) {
        if (data.type != nbt::kCompound) return false;
        nbt::Writer d(out);
        d.root(nbt::kCompound);
        if (const nbt::Tag test = data.get("test")) {  // optionalFieldOf: present and wrong is an error
            Identifier id;
            if (test.type != nbt::kString || !parse_identifier(test.str(), id)) return false;
            d.put_string_raw("test", identifier_or(test.str(), ""));
        }
        i32 size[3];
        if (!three_ints(data.get("size"), size)) return false;
        d.put_int_array("size", size);
        const i32 rotation = index_of(kRotationNames, str_or(data, "rotation", ""));
        const nbt::Tag ignore = data.get("ignore_entities");
        const i32 status = index_of(kStatuses, str_or(data, "status", ""));
        if (rotation < 0 || !ignore.numeric() || status < 0) return false;
        d.put_string("rotation", kRotationNames[rotation]);
        d.put_byte("ignore_entities", ignore.as_double() != 0.0);  // (Codec.BOOL)
        d.put_string("status", kStatuses[status]);
        if (const nbt::Tag error = data.get("error_message")) {
            base::ByteBuf text;
            const text::Result r = text::transcode(error, text);
            if (r == text::Result::kUnsupported) unsupported = true;
            if (r != text::Result::kOk) return false;
            d.put_raw("error_message", static_cast<nbt::Type>(text.data[0]), {text.data + 1, text.len - 1});
        }
        d.end_compound();
        return true;
    };
    bool unsupported = false;
    base::ByteBuf data;
    if (read_data(in.get("data"), data, unsupported)) {
        w.put_raw("data", nbt::kCompound, {data.data + 1, data.len - 1});
    } else if (const nbt::Tag before = old.get("data")) {
        w.put_raw("data", nbt::kCompound, before.bytes());
    } else {
        write_game_master_defaults(kind, 0, state, w);
    }
    if (unsupported) return false;
    // ErrorMarker.LIST_CODEC: each a pos and a text; one that does not decode and there are none.
    const nbt::Tag errors = in.get("errors");
    if (!errors.collection() || errors.size() == 0) return true;
    base::ByteBuf list;
    nbt::Writer l(list);
    l.root(nbt::kList);
    l.begin_list(nbt::kCompound, errors.size());
    for (const nbt::Tag e : errors.elements()) {
        i32 pos[3];
        base::ByteBuf text;
        if (e.type != nbt::kCompound || !three_ints(e.get("pos"), pos)) return true;
        const text::Result r = text::transcode(e.get("text"), text);
        if (r == text::Result::kUnsupported) return false;
        if (r != text::Result::kOk) return true;
        l.begin_compound();
        l.put_int_array("pos", pos);
        l.put_raw("text", static_cast<nbt::Type>(text.data[0]), {text.data + 1, text.len - 1});
        l.end_compound();
    }
    w.put_raw("errors", nbt::kList, {list.data + 1, list.len - 1});
    return true;
}

// The entries of the block entity at `pos` as they are, parsed: what it was given, or what it is by its constructor.
nbt::Tag Game::game_master_entries(BlockPos pos, base::ByteBuf& tag, nbt::Doc& doc) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return {};
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    tag.clear();
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_game_master(world::block_info_of(state).kind, gadgets_[ref->data], state, w);
    w.end_compound();
    if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return {};
    return doc.root();
}

// A block entity's entries are these (written as a compound's payload by `fill`): kept with its components, shown,
// saved again (BlockEntity.setChanged, Level.sendBlockUpdated).
template <class F>
void Game::set_game_master(BlockPos pos, F&& fill) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Gadget& g = gadgets_[ref->data];
    nbt::Doc old;
    const nbt::Tag components = kept_entry(g.keep, "components", old);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    fill(w);
    if (components) w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
    drop_kept(g.keep);
    g.keep = keep_tag({tag.data, tag.len});
    show_decor(pos);
    world_.block_changed(pos.x, pos.y, pos.z);
    world_.mark_dirty(pos.x, pos.z);
}

// BlockEntity.getUpdateTag of the four: saveCustomOnly - what each saves of its own.
void Game::show_game_master(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_game_master(world::block_info_of(state).kind, gadgets_[ref->data], state, w);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// ---------------------------------------------------------------------------- the blocks

// JigsawBlock.getStateForPlacement: its front the face that was clicked; its top, of one that faces up or down, the
// way its placer looks - else up. (FrontAndTop: down_east, down_north, down_south, down_west, up_east, up_north,
// up_south, up_west, west_up, east_up, north_up, south_up.)
BlockState Game::jigsaw_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block) const {
    static constexpr u8 kDownOrUp[4] = {1, 2, 3, 0};  // of a top north, south, west, east: north 1, south 2, west 3, east 0
    static constexpr u8 kSide[4] = {10, 11, 8, 9};    // of a front north, south, west, east
    const u32 front = u.direction;
    if (front == world::kDown || front == world::kUp) {
        const u32 top = world::opposite(horizontal_direction(ents_.yaw[pi]));
        return static_cast<BlockState>(block.first_state + (front == world::kUp ? 4u : 0u) + kDownOrUp[top - world::kNorth]);
    }
    return static_cast<BlockState>(block.first_state + kSide[front - world::kNorth]);
}

// TestBlock.getStateForPlacement: the mode its item names (BLOCK_STATE), or the first.
BlockState Game::test_block_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block) const {
    const Inventory& inv = players_[pi].menu.inv;
    const ItemStack& held = u.hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    const item::Patches::Found properties = item::effective(held, item::component::kBlockState);
    if (properties.state != item::Patches::State::kSet) return static_cast<BlockState>(block.first_state);
    proto::Reader r(properties.value);
    u32 mode = kStart;
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        const std::string_view name = r.str(32767), value = r.str(32767);
        if (const i32 m = index_of(kTestModes, value); name == "mode" && m >= 0) mode = static_cast<u32>(m);
    }
    return static_cast<BlockState>(block.first_state + mode);
}

// useWithoutItem of the four: a game master's click opens its screen - its client's own doing (openJigsawBlock and
// the like are the client's) - and nobody else's does anything.
Game::Used Game::use_game_master(u32 pi, BlockPos pos, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return Used::kPass;
    return game_master(pi) ? Used::kSuccess : Used::kPass;
}

// StructureBlock.setPlacedBy -> StructureBlockEntity.createdBy: its author is who placed it.
void Game::structure_block_placed_by(u32 pi, BlockPos pos) {
    base::ByteBuf doc_bytes;
    nbt::Doc doc;
    const nbt::Tag e = game_master_entries(pos, doc_bytes, doc);
    if (!e) return;
    set_game_master(pos, [&](nbt::Writer& w) {
        for (const nbt::Tag t : e.entries()) {
            if (const std::string_view name = t.name(); name == "author")
                w.put_string("author", players_[pi].name);
            else
                w.put_raw(t.name(), t.type, t.bytes());
        }
    });
}

// TestBlock.neighborChanged and StructureBlock.neighborChanged: a signal that comes powers it and sets it off, one
// that goes is only remembered. A test block that starts a test is not set off by one (its test does that).
void Game::game_master_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const bool signal = has_neighbour_signal(pos);
    if (info.kind == block_kind::kTestBlock) {
        base::ByteBuf bytes;
        nbt::Doc doc;
        const u32 mode = static_cast<u32>(index_of(kTestModes, str_or(game_master_entries(pos, bytes, doc), "mode", "start")));
        if (mode == kStart) return;
        Gadget& g = gadgets_[ref->data];
        const bool powered = g.value & kTestPowered;
        if (signal && !powered) {
            g.value |= kTestPowered;
            test_block_trigger(pos, mode);
        } else if (!signal && powered) {
            g.value &= ~kTestPowered;
        }
        world_.mark_dirty(pos.x, pos.z);
        return;
    }
    // StructureBlock: setPowered, and what its mode does - which is a structure's to save, load or forget (not here).
    base::ByteBuf doc_bytes;
    nbt::Doc doc;
    const nbt::Tag e = game_master_entries(pos, doc_bytes, doc);
    const bool powered = bool_or(e, "powered", false);
    if (signal == powered) return;
    set_game_master(pos, [&](nbt::Writer& w) {
        for (const nbt::Tag t : e.entries()) {
            if (const std::string_view name = t.name(); name == "powered")
                w.put_byte("powered", signal ? 1 : 0);
            else
                w.put_raw(t.name(), t.type, t.bytes());
        }
    });
    (void)state;
}

// TestBlockEntity.trigger: one that starts gives its signal and says what it is set to say; one that logs says it;
// every other is only triggered.
void Game::test_block_trigger(BlockPos pos, u32 mode) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    if (mode == kStart) {
        gadgets_[ref->data].value |= kTestPowered;
        update_neighbors_at(pos, world::block_of(world_.block(pos.x, pos.y, pos.z)));
    } else {
        gadgets_[ref->data].value |= kTestTriggered;
    }
    if (mode != kStart && mode != kLog) return;
    base::ByteBuf bytes;
    nbt::Doc doc;
    const std::string_view message = str_or(game_master_entries(pos, bytes, doc), "message", "");
    // TestBlockEntity.log: "Test {} (at {}): {}", where the message is not blank.
    if (message.find_first_not_of(" \t\n\r\f\v") != std::string_view::npos)
        LOG_INFO("Test %s (at BlockPos{x=%d, y=%d, z=%d}): %.*s", std::string(kTestModes[mode]).c_str(), pos.x, pos.y, pos.z,
                 static_cast<int>(message.size()), message.data());
}

// TestBlock.tick -> TestBlockEntity.reset: not triggered; one that starts gives no signal any more.
void Game::tick_test_block(BlockState state, BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    gadgets_[ref->data].value &= ~kTestTriggered;
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (index_of(kTestModes, str_or(game_master_entries(pos, bytes, doc), "mode", "start")) != kStart) return;
    gadgets_[ref->data].value &= ~kTestPowered;
    update_neighbors_at(pos, world::block_of(state));
}

// TestBlock.ownSignal: fifteen every way from one that starts - by its state - while its block entity is powered.
u32 Game::test_block_signal(BlockState state, BlockPos pos) const {
    if (mode_of(state) != kStart) return 0;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    return ref && !(ref->data & kOpaqueBlockEntity) && (gadgets_[ref->data].value & kTestPowered) ? 15 : 0;
}

// ---------------------------------------------------------------------------- what their screens send

// ServerGamePacketListenerImpl.handleSetJigsawBlock
void Game::on_set_jigsaw_block(u32 pi, const sb::SetJigsawBlock& p) {
    if (!game_master(pi)) return;
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (world::block_info_of(state).kind != block_kind::kJigsaw) return;
    set_game_master(p.pos, [&](nbt::Writer& w) {
        w.put_string("name", identifier_or(p.name, ""));
        w.put_string("target", identifier_or(p.target, ""));
        w.put_string("pool", identifier_or(p.pool, ""));
        w.put_string("final_state", p.final_state);
        w.put_string("joint", kJoints[p.joint]);
        w.put_int("placement_priority", p.placement_priority);
        w.put_int("selection_priority", p.selection_priority);
    });
}

// ServerGamePacketListenerImpl.handleSetTestBlock: its mode - which its block takes (setMode: UPDATE_CLIENTS) - and its
// message.
void Game::on_set_test_block(u32 pi, const sb::SetTestBlock& p) {
    if (!game_master(pi)) return;
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (world::block_info_of(state).kind != block_kind::kTestBlock) return;
    const world::BlockEntityRef* ref = world_.block_entity(p.pos.x, p.pos.y, p.pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const BlockState now = static_cast<BlockState>(world::block_info_of(state).first_state + p.mode);
    if (now != state) set_block(p.pos, now, kUpdateClients);
    set_game_master(p.pos, [&](nbt::Writer& w) {
        w.put_string("mode", kTestModes[p.mode]);
        w.put_string("message", p.message);
    });
}

// ServerGamePacketListenerImpl.handleSetStructureBlock: all it holds, its mode into its block (setMode); then what
// was asked - to save (no structure is saved here), to load (none is loaded here), to find its corners
// (detectSize) - and what came of it, said to who asked.
void Game::on_set_structure_block(u32 pi, const sb::SetStructureBlock& p) {
    if (!game_master(pi)) return;
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (world::block_info_of(state).kind != block_kind::kStructureBlock) return;
    const world::BlockEntityRef* ref = world_.block_entity(p.pos.x, p.pos.y, p.pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    base::ByteBuf doc_bytes;
    nbt::Doc doc;
    const nbt::Tag before = game_master_entries(p.pos, doc_bytes, doc);
    const std::string name = p.name.empty() ? std::string() : identifier_or(p.name, "");
    const std::string author(str_or(before, "author", ""));
    const bool powered = bool_or(before, "powered", false);
    i32 offset[3] = {p.offset[0], p.offset[1], p.offset[2]}, size[3] = {p.size[0], p.size[1], p.size[2]};
    const auto fill = [&](nbt::Writer& w) {
        w.put_string("name", name);
        w.put_string("author", author);
        w.put_string("metadata", p.data);
        w.put_int("posX", offset[0]), w.put_int("posY", offset[1]), w.put_int("posZ", offset[2]);
        w.put_int("sizeX", size[0]), w.put_int("sizeY", size[1]), w.put_int("sizeZ", size[2]);
        w.put_string("rotation", kRotations[p.rotation]);
        w.put_string("mirror", kMirrors[p.mirror]);
        w.put_string("mode", kStructureModes[p.mode]);
        w.put_byte("ignoreEntities", p.ignore_entities ? 1 : 0);
        w.put_byte("strict", p.strict ? 1 : 0);
        w.put_byte("powered", powered ? 1 : 0);
        w.put_byte("showair", p.show_air ? 1 : 0);
        w.put_byte("showboundingbox", p.show_bounding_box ? 1 : 0);
        w.put_float("integrity", p.integrity);
        w.put_long("seed", p.seed);
    };
    // setMode: "level.setBlock(pos, state.setValue(MODE, mode), 2)"
    if (const BlockState now = static_cast<BlockState>(world::block_info_of(state).first_state + p.mode); now != state)
        set_block(p.pos, now, kUpdateClients);
    set_game_master(p.pos, fill);
    if (name.empty()) {
        system_message(pi, text::Text::translatable("structure_block.invalid_structure_name").arg(p.name), false);
    } else if (p.update_type == kSaveArea) {  // saveStructure: of one that saves - and nothing is saved here
        system_message(pi, text::Text::translatable("structure_block.save_failure").arg(name), false);
    } else if (p.update_type == kLoadArea) {  // isStructureLoadable: none is, here
        system_message(pi, text::Text::translatable("structure_block.load_not_found").arg(name), false);
    } else if (p.update_type == kScanArea) {
        if (p.mode == kSave && structure_corners(p.pos, name, offset, size)) {
            set_game_master(p.pos, fill);
            system_message(pi, text::Text::translatable("structure_block.size_success").arg(name), false);
        } else {
            system_message(pi, text::Text::translatable("structure_block.size_failure"), false);
        }
    }
    world_.block_changed(p.pos.x, p.pos.y, p.pos.z);  // (setChanged, sendBlockUpdated)
}

// StructureBlockEntity.detectSize -> getEnclosingBoundingBox: the structure blocks of the same name in corner mode
// within eighty blocks, any height; one makes a box with this block, two or more one of their own. A box more than
// one block across every way is what is between its corners: `offset` and `size` say it.
bool Game::structure_corners(BlockPos self, std::string_view name, i32 offset[3], i32 size[3]) {
    i32 lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    u32 found = 0;
    for (const Gadget& g : gadgets_) {
        if (!g.alive || std::abs(g.x - self.x) > kScanRange || std::abs(g.z - self.z) > kScanRange) continue;
        const BlockPos at{g.x, g.y, g.z};
        if (world::block_info_of(world_.block(at.x, at.y, at.z)).kind != block_kind::kStructureBlock) continue;
        base::ByteBuf doc_bytes;
        nbt::Doc doc;
        const nbt::Tag e = game_master_entries(at, doc_bytes, doc);
        if (str_or(e, "mode", "") != kStructureModes[kCorner] || str_or(e, "name", "") != name) continue;
        const i32 p[3] = {at.x, at.y, at.z};
        for (u32 i = 0; i < 3; ++i) {
            lo[i] = found ? std::min(lo[i], p[i]) : p[i];
            hi[i] = found ? std::max(hi[i], p[i]) : p[i];
        }
        ++found;
    }
    if (found == 0) return false;
    if (found == 1) {  // ("encapsulate(selfPos)")
        const i32 p[3] = {self.x, self.y, self.z};
        for (u32 i = 0; i < 3; ++i) lo[i] = std::min(lo[i], p[i]), hi[i] = std::max(hi[i], p[i]);
    }
    const i32 d[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
    if (d[0] <= 1 || d[1] <= 1 || d[2] <= 1) return false;
    const i32 p[3] = {self.x, self.y, self.z};
    for (u32 i = 0; i < 3; ++i) offset[i] = lo[i] - p[i] + 1, size[i] = d[i] - 1;
    return true;
}

// ServerGamePacketListenerImpl.handleTestInstanceBlockAction: a query (what the test is, and how large its structure)
// is answered; anything else sets what the block holds first, then does what was asked - of which nothing that needs
// a structure or runs a test is done here, and says so as vanilla would where there is none to do it with.
void Game::on_test_instance_action(u32 pi, const sb::TestInstanceBlockAction& p) {
    if (!game_master(pi)) return;
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (world::block_info_of(state).kind != block_kind::kTestInstance) return;
    const world::BlockEntityRef* ref = world_.block_entity(p.pos.x, p.pos.y, p.pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const std::string key = p.has_test ? identifier_or(p.test, "") : std::string();
    const gen::test_instance::Test* test = p.has_test ? find_test(key) : nullptr;
    if (p.action == kQuery || p.action == kInit) {
        const text::Text status =
            test ? describe(*test)
                 : std::move(text::Text::translatable("test_instance.description.no_test").color(text::Color::kRed));
        base::ByteBuf encoded;
        status.encode(encoded);
        cb::TestInstanceBlockStatus out{{encoded.data, encoded.len}};
        if (p.action == kQuery && test) {  // getStructureSize: its structure's
            out.has_size = true;
            for (u32 i = 0; i < 3; ++i) out.size[i] = test->size[i];
        }
        send(pi, out);
        return;
    }
    // set(data): Data.STREAM_CODEC - its error message as the client sent it, read as the codec reads it.
    base::ByteBuf error;
    if (!p.error.empty()) {
        nbt::Doc doc;
        if (doc.parse(p.error, nbt::Form::kNameless, nbt::kUntrusted) != nbt::Error::kNone || doc.size() != p.error.size() ||
            text::transcode(doc.root(), error) != text::Result::kOk)
            return kick(pi, "Invalid test instance");
    }
    base::ByteBuf old_bytes;
    nbt::Doc old;
    const nbt::Tag errors = game_master_entries(p.pos, old_bytes, old).get("errors");
    const auto with = [&](u32 status, bool keep_errors) {
        return [&, status, keep_errors](nbt::Writer& w) {
            w.begin_compound("data");
            if (p.has_test) w.put_string("test", key);
            w.put_int_array("size", p.size);
            w.put_string("rotation", kRotationNames[p.rotation]);
            w.put_byte("ignore_entities", p.ignore_entities ? 1 : 0);
            w.put_string("status", kStatuses[status]);
            if (error.len) w.put_raw("error_message", static_cast<nbt::Type>(error.data[0]), {error.data + 1, error.len - 1});
            w.end_compound();
            if (keep_errors && errors) w.put_raw("errors", nbt::kList, errors.bytes());
        };
    };
    set_game_master(p.pos, with(p.status, true));
    const auto red = [](text::Text t) { return std::move(t.color(text::Color::kRed)); };
    const auto at = [&](std::string_view key_) {
        return red(std::move(text::Text::translatable(key_).arg(p.pos.x).arg(p.pos.y).arg(p.pos.z)));
    };
    switch (p.action) {
        case kReset: {
            // resetTest: the barriers about its structure go (removeBarriers), so do its errors (clearErrorMarkers);
            // no structure is placed here (placeStructure: no "reset_success"); it is cleared.
            test_instance_barriers(p.pos, test, p.size, p.rotation);
            set_game_master(p.pos, with(kCleared, false));
            break;
        }
        case kSaveTest:
        case kExport:
            // saveTest: the test's structure, or the test's own name - of a block that names none, it cannot.
            if (!p.has_test) {
                system_message(pi, at("test_instance_block.error.unable_to_save"), false);
            } else if (p.action == kExport) {  // export: "testTemplates() == null" on a server that runs no tests
                system_message(pi, red(text::Text::literal("Test structure exporting is disabled")), false);
            }
            break;
        case kRun:
            // runTest: a test the registry has, whose structure is placed - and none is, here.
            system_message(pi, at(test ? "test_instance_block.error.no_test_structure" : "test_instance_block.error.no_test"),
                           false);
            break;
        default: break;
    }
    world_.block_changed(p.pos.x, p.pos.y, p.pos.z);  // ("sendBlockUpdated(pos, AIR, state, 3)")
}

// TestInstanceBlockEntity.removeBarriers -> processStructureBoundary: the barriers in the shell a block out from its
// structure's box - its floor and its sides, and its ceiling but of a test with sky access - are taken away.
void Game::test_instance_barriers(BlockPos pos, const gen::test_instance::Test* test, const i32 size[3], u32 rotation) {
    (void)test;  // (the tests of the registry: none has padding, and none sky access)
    // getStructurePos: a block up and one south of it; getTransformedSize: x and z swapped by a quarter turn.
    const bool swapped = rotation == 1 || rotation == 3;
    const i32 sx = swapped ? size[2] : size[0], sy = size[1], sz = swapped ? size[0] : size[2];
    const i32 c[3] = {pos.x, pos.y + 1, pos.z + 1}, d[3] = {sx - 1, sy - 1, sz - 1};
    // AABB.of(BoundingBox.fromCorners(corner, corner + size - 1)): the cells' box; low a block out from its least
    // corner, high a block on from its greatest (BlockPos.containing of the box's far corner).
    i32 lo[3], hi[3];
    for (u32 i = 0; i < 3; ++i) lo[i] = std::min(c[i], c[i] + d[i]) - 1, hi[i] = std::max(c[i], c[i] + d[i]) + 1;
    const BlockState barrier = static_cast<BlockState>(gen::block::kBarrier);
    for (i32 x = lo[0]; x <= hi[0]; ++x) {
        for (i32 y = lo[1]; y <= hi[1]; ++y) {
            for (i32 z = lo[2]; z <= hi[2]; ++z) {
                const bool edge = x == lo[0] || x == hi[0] || z == lo[2] || z == hi[2] || y == lo[1];
                if (!edge && y != hi[1]) continue;
                if (world::block_of(world_.block(x, y, z)) == world::block_of(barrier)) set_block({x, y, z}, world::kAir);
            }
        }
    }
}

}  // namespace server
