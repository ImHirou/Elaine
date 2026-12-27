// SPDX-License-Identifier: GPL-3.0-or-later
// The blocks of a game master (GameMasterBlock): the jigsaw, the structure block, the test block and the test instance
// block - what a map maker marks out structures and tests with. Each is a block entity that holds a few names and
// numbers, a screen that its client opens by itself - for a player in creative mode with the permission of a game
// master (Player.canUseGameMasterBlocks) - and a packet that screen sends back.
//
// From the 26.3 jar, each function names the method it follows: JigsawBlock (getStateForPlacement, useWithoutItem),
// JigsawBlockEntity (loadAdditional, saveAdditional, generate), StructureBlock (useWithoutItem, setPlacedBy, neighborChanged,
// trigger), StructureBlockEntity (loadAdditional, saveAdditional, setStructureName, usedBy, createdBy, setMode, detectSize,
// getEnclosingBoundingBox, saveStructure, isStructureLoadable, placeStructureIfSameSize, loadStructureInfo, placeStructure,
// unloadStructure), TestBlock (getStateForPlacement, useWithoutItem, tick, neighborChanged, ownSignal), TestBlockEntity
// (loadAdditional, saveAdditional, setMode, reset, trigger, log), TestInstanceBlock (useWithoutItem), TestInstanceBlockEntity
// (Data.CODEC, ErrorMarker.CODEC, loadAdditional, saveAdditional), ServerGamePacketListenerImpl (handleSetJigsawBlock,
// handleJigsawGenerate, handleSetStructureBlock, handleSetTestBlock, handleTestInstanceBlockAction).
//
// What each saves is its Gadget's kept tag, the entries in the order its class writes them, as its loadAdditional
// left them (a name that is no identifier is the default, a number out of range is held to it). A block entity that
// was never given a tag has none kept: what it is then is what its constructor made of its block's state. The test
// block's `powered` - which its signal asks - is the Gadget's value (bit 0), with `triggered` beside it (bit 1),
// which nobody saves.
//
// Templates, in and out of the world, are server/structures.cpp's; what a test instance block does with the room of its test is
// server/tests/instance.cpp's.
#include "base/log.hpp"
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"
#include "server/save/tag_values.hpp"
#include "server/structures.hpp"
#include "server/tests/instance.hpp"
#include "text/component.hpp"
#include "worldgen/names.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
using redstone::step;

namespace {

enum : u32 { kStart, kLog, kFail, kAccept };                           // TestBlockMode
enum : u32 { kInit, kQuery, kSet, kReset, kSaveTest, kExport, kRun };  // ServerboundTestInstanceBlockActionPacket.Action
enum : u32 { kUpdateData, kSaveArea, kLoadArea, kScanArea };           // StructureBlockEntity.UpdateType
// StringRepresentable.fromEnum: the serialized name.
constexpr std::string_view kTestModes[4] = {"start", "log", "fail", "accept"};
constexpr std::string_view kJoints[2] = {"rollable", "aligned"};
constexpr i32 kScanRange = 80;  // StructureBlockEntity.SCAN_CORNER_BLOCKS_RANGE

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

// (TagValueInput's getters - a number of any kind, a string - and BlockPos.CODEC: server/save/tag_values.hpp.)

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
        case block_kind::kStructureBlock: {  // the StructureBlockEntity constructor: its mode is its block's
            StructureBlockData made;
            made.mode = mode_of(state) & 3;
            made.write(w);
            break;
        }
        case block_kind::kTestBlock:  // the TestBlockEntity constructor: its mode is its block's
            w.put_string("mode", kTestModes[mode_of(state) & 3]);
            w.put_string("message", "");
            w.put_byte("powered", (value & kTestPowered) ? 1 : 0);
            break;
        default: {  // TestInstanceBlockEntity: a Data of nothing, no errors
            TestBlockData().write(w);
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
        case block_kind::kStructureBlock: StructureBlockData::read(in).write(w); return true;
        case block_kind::kTestBlock: {  // (`powered` is the Gadget's: load_game_master)
            const i32 mode = index_of(kTestModes, str_or(in, "mode", ""));
            w.put_string("mode", kTestModes[mode >= 0 ? mode : i32{kFail}]);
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
        const i32 status = index_of(kTestStatuses, str_or(data, "status", ""));
        if (rotation < 0 || !ignore.numeric() || status < 0) return false;
        d.put_string("rotation", kRotationNames[rotation]);
        d.put_byte("ignore_entities", ignore.as_bool());
        d.put_string("status", kTestStatuses[status]);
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
// saved again (BlockEntity.setChanged, Level.sendBlockUpdated). `told`: not so, and whoever sees the block hears nothing of it;
// who is sent its chunk from here on has it as it is.
void Game::keep_game_master(BlockPos pos, std::span<const u8> entries, bool told) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Gadget& g = gadgets_[ref->data];
    nbt::Doc old;
    const nbt::Tag components = kept_entry(g.keep, "components", old);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.put_raw(entries);
    if (components) w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
    drop_kept(g.keep);
    g.keep = keep_tag({tag.data, tag.len});
    show_decor(pos);
    if (told) world_.block_changed(pos.x, pos.y, pos.z);
    world_.mark_dirty(pos.x, pos.z);
}
template <class F>
void Game::set_game_master(BlockPos pos, F&& fill, bool told) {
    base::ByteBuf entries;
    nbt::Writer w(entries);
    fill(w);
    keep_game_master(pos, {entries.data, entries.len}, told);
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
void Game::game_master_neighbor_changed(const BlockInfo& info, BlockPos pos) {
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
    // StructureBlock: "setPowered(true); trigger(serverLevel, structureBlock)" - what its mode does, in memory alone.
    StructureBlockData data;
    if (!Structures::block_at(*this, pos, data) || signal == data.powered) return;
    data.powered = signal;
    Structures::set_block(*this, pos, data, false);  // ("this.powered = powered;", and no more)
    if (!signal) return;
    switch (data.mode) {
        case kStructureSave: {  // "structureBlock.saveStructure(false)"
            Structures::Area area;
            if (!data.name.empty() && Structures::area_of(pos, data, area))
                Structures::remember(*this, data.name, Structures::make(*this, data.name, area, data.author));
            break;
        }
        case kStructureLoad:  // "placeStructure(level)": whatever its size
            if (data.name.empty() || !Structures::may_load_by_signal(*this, pos)) break;
            if (const Templates::Ptr t = shared_.templates().get(data.name)) Structures::load_block(*this, pos, data, *t, true);
            break;
        case kStructureCorner:  // unloadStructure
            if (!data.name.empty()) shared_.templates().remove(data.name);
            break;
        default: break;
    }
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

// ServerGamePacketListenerImpl.handleJigsawGenerate -> JigsawBlockEntity.generate: from its pool, by its target, from the block
// it looks at on. (A pool there is not is an exception in vanilla, which its packet ends with: nothing, and a line in the log.)
void Game::on_jigsaw_generate(u32 pi, const sb::JigsawGenerate& p) {
    if (!game_master(pi)) return;
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (world::block_info_of(state).kind != block_kind::kJigsaw) return;
    base::ByteBuf bytes;
    nbt::Doc doc;
    const nbt::Tag e = game_master_entries(p.pos, bytes, doc);
    const std::string pool(str_or(e, "pool", "")), target(str_or(e, "target", ""));
    const u32 from = pool.starts_with("minecraft:") ? worldgen::find_pool(std::string_view(pool).substr(10)) : ~0u;
    if (from == ~0u) {
        LOG_WARN("The jigsaw block at %d, %d, %d draws from %s, a pool there is not", p.pos.x, p.pos.y, p.pos.z, pool.c_str());
        return;
    }
    // FrontAndTop: four that look down, four up, then west, east, north, south.
    static constexpr u8 kSides[4] = {world::kWest, world::kEast, world::kNorth, world::kSouth};
    const u32 way = mode_of(state), front = way < 4 ? u32{world::kDown} : way < 8 ? u32{world::kUp} : u32{kSides[way - 8]};
    // (Its screen asks for twenty levels at the most, and vanilla takes any number: how far one goes is held to 128 blocks, how
    // often it branches to nothing.)
    constexpr i32 kMostLevels = 20;
    Structures::jigsaw(*this, from, target, std::min(p.levels, kMostLevels), step(p.pos, front), p.keep_jigsaws);
}

// ---------------------------------------------------------------------------- the structure block

StructureBlockData StructureBlockData::read(nbt::Tag in) {
    StructureBlockData d;
    // setStructureName(String): none for "", and for what Identifier.tryParse does not take.
    const std::string_view name = str_or(in, "name", "");
    if (!name.empty()) d.name = identifier_or(name, "");
    d.author = nbt::to_utf8(str_or(in, "author", ""));
    d.metadata = nbt::to_utf8(str_or(in, "metadata", ""));
    static constexpr std::string_view kPos[3] = {"posX", "posY", "posZ"}, kSize[3] = {"sizeX", "sizeY", "sizeZ"};
    for (u32 i = 0; i < 3; ++i) {
        d.pos[i] = std::clamp(int_or(in, kPos[i], d.pos[i]), -kMost, kMost);
        d.size[i] = std::clamp(int_or(in, kSize[i], 0), 0, kMost);
    }
    const i32 rotation = index_of(kStructureRotations, str_or(in, "rotation", ""));
    const i32 mirror = index_of(kStructureMirrors, str_or(in, "mirror", ""));
    const i32 mode = index_of(kStructureModes, str_or(in, "mode", ""));
    d.rotation = rotation >= 0 ? static_cast<u32>(rotation) : 0;
    d.mirror = mirror >= 0 ? static_cast<u32>(mirror) : 0;
    d.mode = mode >= 0 ? static_cast<u32>(mode) : u32{kStructureData};
    d.ignore_entities = bool_or(in, "ignoreEntities", true);
    d.strict = bool_or(in, "strict", false);
    d.powered = bool_or(in, "powered", false);
    d.show_air = bool_or(in, "showair", false);
    d.show_box = bool_or(in, "showboundingbox", true);
    d.integrity = float_or(in, "integrity", 1.0f);
    d.seed = long_or(in, "seed", 0);
    return d;
}

void StructureBlockData::write(nbt::Writer& w) const {
    w.put_string("name", name);
    w.put_string("author", author);
    w.put_string("metadata", metadata);
    w.put_int("posX", pos[0]), w.put_int("posY", pos[1]), w.put_int("posZ", pos[2]);
    w.put_int("sizeX", size[0]), w.put_int("sizeY", size[1]), w.put_int("sizeZ", size[2]);
    w.put_string("rotation", kStructureRotations[rotation]);
    w.put_string("mirror", kStructureMirrors[mirror]);
    w.put_string("mode", kStructureModes[mode]);
    w.put_byte("ignoreEntities", ignore_entities ? 1 : 0);
    w.put_byte("strict", strict ? 1 : 0);
    w.put_byte("powered", powered ? 1 : 0);
    w.put_byte("showair", show_air ? 1 : 0);
    w.put_byte("showboundingbox", show_box ? 1 : 0);
    w.put_float("integrity", integrity);
    w.put_long("seed", seed);
}

bool Game::Structures::block_at(Game& g, BlockPos at, StructureBlockData& out) {
    if (world::block_info_of(g.world_.block(at.x, at.y, at.z)).kind != block_kind::kStructureBlock) return false;
    base::ByteBuf bytes;
    nbt::Doc doc;
    const nbt::Tag e = g.game_master_entries(at, bytes, doc);
    if (!e) return false;
    out = StructureBlockData::read(e);
    return true;
}

void Game::Structures::set_block(Game& g, BlockPos at, const StructureBlockData& data, bool told) {
    g.set_game_master(at, [&](nbt::Writer& w) { data.write(w); }, told);
}

// What one that saves lies before. False: "if (this.mode != StructureMode.SAVE) return false".
bool Game::Structures::area_of(BlockPos at, const StructureBlockData& d, Area& out) {
    if (d.mode != kStructureSave) return false;
    out.at = {at.x + d.pos[0], at.y + d.pos[1], at.z + d.pos[2]};
    std::copy_n(d.size, 3, out.size);
    out.ignore_entities = d.ignore_entities;
    return true;
}

// Whether a structure block that a signal has come to may load: in vanilla always, and one whose structure lies over itself and
// powers it again does so until a million updates have run, each time with all that a structure has to be asked. So many in one
// tick, then no more of them in it.
bool Game::Structures::may_load_by_signal(Game& g, BlockPos at) {
    constexpr u32 kMost = 64;
    constexpr usize kMostSaid = 64;
    SignalLoads& s = g.signal_loads_;
    if (s.tick != g.tick_) s.tick = g.tick_, s.count = 0;
    if (LIKELY(s.count++ < kMost)) return true;
    if (s.count == kMost + 1 && s.said.size() < kMostSaid && std::ranges::find(s.said, at) == s.said.end()) {
        s.said.push_back(at);
        LOG_WARN(
            "Structure blocks were told by a signal to load %u structures in one tick: the one at %d, %d, %d is left out, and "
            "whatever comes behind it",
            kMost, at.x, at.y, at.z);
    }
    return false;
}

// StructureBlockEntity.placeStructure(level, structureTemplate): it takes the template's author and size, then it is placed.
void Game::Structures::load_block(Game& g, BlockPos at, StructureBlockData d, const worldgen::LooseTemplate& t, bool by_signal) {
    d.author = t.author;
    d.size[0] = t.size.x, d.size[1] = t.size.y, d.size[2] = t.size.z;
    set_block(g, at, d, false);  // (loadStructureInfo: "this.setChanged()"; who sees it is told by the screen's handler)
    Settings settings;
    settings.rotation = d.rotation, settings.mirror = d.mirror;
    settings.known_shape = d.strict, settings.ignore_entities = d.ignore_entities;
    settings.bring = !by_signal;
    worldgen::LegacyRandom rot = random_of(d.seed), loot = random_of(d.seed);
    if (d.integrity < 1.0f) {  // (of what is no number: nothing is left out)
        // "clearProcessors().addProcessor(new BlockRotProcessor(Mth.clamp(this.integrity, 0.0F, 1.0F)))"
        settings.integrity = d.integrity >= 0.0f ? d.integrity : 0.0f;
        settings.random = &rot;
    }
    const u32 flags =
        kUpdateClients | (d.strict ? kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace : 0u);
    place(g, t, {at.x + d.pos[0], at.y + d.pos[1], at.z + d.pos[2]}, settings, loot, flags);
}

// ServerGamePacketListenerImpl.handleSetStructureBlock: all it holds, its mode into its block (setMode); then what
// was asked - to save, to load, to find its corners - and what came of it, said to who asked.
void Game::on_set_structure_block(u32 pi, const sb::SetStructureBlock& p) {
    if (!game_master(pi)) return;
    StructureBlockData d;
    if (!Structures::block_at(*this, p.pos, d)) return;
    // setMode: "level.setBlock(pos, state.setValue(MODE, mode), 2)"
    const BlockState state = world_.block(p.pos.x, p.pos.y, p.pos.z);
    if (const BlockState now = static_cast<BlockState>(world::block_info_of(state).first_state + p.mode); now != state)
        set_block(p.pos, now, kUpdateClients);
    d.name = p.name.empty() ? std::string() : identifier_or(p.name, "");
    d.metadata = p.data;
    std::copy_n(p.offset, 3, d.pos);
    std::copy_n(p.size, 3, d.size);
    d.rotation = p.rotation, d.mirror = p.mirror, d.mode = p.mode;
    d.ignore_entities = p.ignore_entities, d.strict = p.strict;
    d.show_air = p.show_air, d.show_box = p.show_bounding_box;
    d.integrity = p.integrity, d.seed = p.seed;
    Structures::set_block(*this, p.pos, d);
    const auto say = [&](std::string_view key) { system_message(pi, text::Text::translatable(key).arg(d.name), false); };
    if (d.name.empty()) {
        system_message(pi, text::Text::translatable("structure_block.invalid_structure_name").arg(p.name), false);
    } else if (p.update_type == kSaveArea) {
        Structures::Area area;
        Templates::Ptr made;
        if (Structures::area_of(p.pos, d, area)) made = Structures::make(*this, d.name, area, d.author);
        if (made)
            Structures::to_disk(*this, d.name, std::move(made), pi);  // (which says what came of it, when it is there)
        else
            say("structure_block.save_failure");
    } else if (p.update_type == kLoadArea) {
        // isStructureLoadable, placeStructureIfSameSize: one of another size than was thought is first shown (loadStructureInfo).
        const Templates::Ptr t = d.mode == kStructureLoad ? shared_.templates().get(d.name) : nullptr;
        if (!t) {
            say("structure_block.load_not_found");
        } else if (t->size == worldgen::Pos{d.size[0], d.size[1], d.size[2]}) {
            Structures::load_block(*this, p.pos, d, *t, false);
            say("structure_block.load_success");
        } else {
            d.author = t->author;
            d.size[0] = t->size.x, d.size[1] = t->size.y, d.size[2] = t->size.z;
            Structures::set_block(*this, p.pos, d);
            say("structure_block.load_prepare");
        }
    } else if (p.update_type == kScanArea) {
        if (d.mode == kStructureSave && structure_corners(p.pos, d.name, d.pos, d.size)) {
            Structures::set_block(*this, p.pos, d);
            say("structure_block.size_success");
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
        StructureBlockData other;
        if (!Structures::block_at(*this, at, other) || other.mode != kStructureCorner || other.name != name) continue;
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
// is answered; anything else sets what the block holds first, then does what was asked.
void Game::on_test_instance_action(u32 pi, const sb::TestInstanceBlockAction& p) {
    if (!game_master(pi)) return;
    TestBlockData d;
    if (!TestBlocks::at(*this, p.pos, d)) return;
    d = {};
    if (p.has_test) d.test = identifier_or(p.test, "");
    if (p.action == kQuery || p.action == kInit) {
        const TestInstance* const test = p.has_test ? find_test(d.test) : nullptr;
        const text::Text status =
            test ? describe(*test)
                 : std::move(text::Text::translatable("test_instance.description.no_test").color(text::Color::kRed));
        base::ByteBuf encoded;
        status.encode(encoded);
        cb::TestInstanceBlockStatus out{{encoded.data, encoded.len}};
        if (p.action == kQuery && test)  // getStructureSize: its structure's
            if (const Templates::Ptr t = shared_.templates().get(test->structure)) {
                out.has_size = true;
                out.size[0] = t->size.x, out.size[1] = t->size.y, out.size[2] = t->size.z;
            }
        send(pi, out);
        return;
    }
    // set(data): Data.STREAM_CODEC - its error message as the client sent it, read as the codec reads it.
    if (!p.error.empty()) {
        base::ByteBuf error;
        nbt::Doc doc;
        if (doc.parse(p.error, nbt::Form::kNameless, nbt::kUntrusted) != nbt::Error::kNone || doc.size() != p.error.size() ||
            text::transcode(doc.root(), error) != text::Result::kOk)
            return kick_malformed(pi, proto::ids::play::sb::kTestInstanceBlockAction);
        d.error.assign(error.data, error.data + error.len);
    }
    std::copy_n(p.size, 3, d.size);
    d.rotation = p.rotation, d.ignore_entities = p.ignore_entities, d.status = p.status;
    TestBlocks::set(*this, p.pos, d);
    // (By its handle: a run in another dimension is stopped from here, and rows may move while that is waited for.)
    const entity::Handle who = ents_.handle(pi);
    const TestBlocks::Say say = [&](const text::Text& what) {
        if (const u32 row = ents_.resolve(who); row < players_.size()) system_message(row, what, false);
    };
    switch (p.action) {
        case kReset: TestBlocks::reset(*this, p.pos, say); break;
        case kSaveTest: TestBlocks::save(*this, p.pos, say); break;
        case kExport: TestBlocks::export_test(*this, p.pos, say); break;
        case kRun: TestBlocks::run(*this, p.pos, say); break;
        default: break;
    }
    world_.block_changed(p.pos.x, p.pos.y, p.pos.z);  // ("sendBlockUpdated(pos, AIR, state, 3)")
}

}  // namespace server
