// SPDX-License-Identifier: GPL-3.0-or-later
// The command block, the chain command block and the repeating command block: what runs their command, in which
// order, and what they say of it.
//
// Vanilla's (26.3), read in the jar:
//   CommandBlock (neighborChanged, setPoweredAndUpdate, tick, execute, executeChain, useWithoutItem,
//   getAnalogOutputSignal, setPlacedBy, getStateForPlacement), CommandBlockEntity (setAutomatic, onModeSwitch,
//   scheduleTick, markConditionMet, getMode, isConditional, saveAdditional, loadAdditional, the implicit CUSTOM_NAME),
//   its BaseCommandBlock (performCommand, save, load, setCommand, createCommandSourceStack: the block's middle, turned
//   as it faces, a game master, named "@" or as it is named), BaseCommandBlock.CloseableCommandBlockSource
//   ("[HH:mm:ss] " and what it was told, as LastOutput), CommandSourceStack.sendSuccess / sendFailure /
//   broadcastToAdmins (server/commands/commands.cpp: Game::command_success), ServerPlayer.openCommandBlock,
//   ServerGamePacketListenerImpl.handleSetCommandBlock and handleSetCommandMinecart.
//
// A command block's command is run as a player's is (Game::run_command), from a source of its own; a command counts
// as a success where it does not end in a failure (vanilla's callback: no CommandSyntaxException). Without `execute`
// a line runs once, so a block's SuccessCount - what a comparator reads - is 0 or 1.
//
// A cart with a command block has a BaseCommandBlock of its own (Cart::command), run by an activator rail and set by its own
// packet: MinecartCommandBlock's MinecartCommandBase - its source is the cart: where that is, by its name, and "@s".
#include <cctype>
#include <cstdio>
#include <ctime>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"
#include "text/text.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;

namespace {

// CommandBlock's states: conditional (true, false), then facing (north, east, south, west, up, down).
constexpr u32 kConditionalStride = 6;
constexpr u32 kFacings[6] = {world::kNorth, world::kEast, world::kSouth, world::kWest, world::kUp, world::kDown};
u32 facing_of(BlockState s) { return kFacings[(s - world::block_info_of(s).first_state) % kConditionalStride]; }
bool conditional_of(BlockState s) { return (s - world::block_info_of(s).first_state) / kConditionalStride == 0; }
u32 facing_index(u32 dir) {
    for (u32 i = 0; i < 6; ++i)
        if (kFacings[i] == dir) return i;
    return 0;
}

// CommandBlockEntity.Mode, by block (getMode).
enum class Mode : u8 { kSequence, kAuto, kRedstone };
Mode mode_of(BlockState s) {
    const u32 block = world::block_of(s);
    return block == world::block_of(gen::block::kChainCommandBlock)       ? Mode::kSequence
           : block == world::block_of(gen::block::kRepeatingCommandBlock) ? Mode::kAuto
                                                                          : Mode::kRedstone;
}

// Direction.toYRot: "(data2d & 3) * 90" - south 0, west 90, north 180, east 270; up and down (data2d -1) 270.
float y_rot(u32 dir) {
    switch (dir) {
        case world::kSouth: return 0.0f;
        case world::kWest: return 90.0f;
        case world::kNorth: return 180.0f;
        default: return 270.0f;
    }
}

bool equals_ignore_case(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (usize i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

// A text kept as a tag of its own (type, payload) out of an entry of a tag: BlockEntity.parseCustomNameSafe - none for
// what is no text. False: a text with parts this server does not read.
bool text_of(nbt::Tag entry, std::vector<u8>& out) {
    out.clear();
    if (!entry) return true;
    base::ByteBuf value;
    const text::Result r = text::transcode(entry, value, true);
    if (r == text::Result::kUnsupported) return false;
    if (r == text::Result::kOk) out.assign(value.data, value.data + value.len);
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------- the entries

CommandBlockState* Game::command_block_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < command_blocks_.size() && command_blocks_[entry].gadget == gadget
               ? &command_blocks_[entry]
               : nullptr;
}

// The CommandBlockEntity a CommandBlock makes: "setAutomatic(this.automatic)" - a chain command block's is - before it
// is anywhere (nothing scheduled).
void Game::new_command_block(u32 gadget, BlockState state) {
    u32 entry;
    if (!command_block_free_.empty()) {
        entry = command_block_free_.back();
        command_block_free_.pop_back();
    } else {
        entry = static_cast<u32>(command_blocks_.size());
        command_blocks_.emplace_back();
    }
    command_blocks_[entry] = {};
    command_blocks_[entry].gadget = gadget;
    command_blocks_[entry].automatic = mode_of(state) == Mode::kSequence;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::command_block_freed(u32 gadget) {
    if (CommandBlockState* c = command_block_of(gadget)) {
        *c = {};
        command_block_free_.push_back(static_cast<u32>(c - command_blocks_.data()));
    }
}

// ---------------------------------------------------------------------------- what it keeps

// CommandBlockEntity.loadAdditional: BaseCommandBlock.load, then powered, conditionMet, auto (setAutomatic: the
// caller's - it may schedule). False: a text with parts this server does not read.
bool Game::read_command_block_tag(nbt::Tag tag, CommandBlockState& out, std::string& why) {
    const nbt::Tag command = tag.get("Command");
    out.command = command.type == nbt::kString ? nbt::to_utf8(command.str()) : std::string();
    out.success = int_or(tag, "SuccessCount", 0);
    if (!text_of(tag.get("CustomName"), out.custom_name)) {
        why = "Names with parts of a text this server does not read";
        return false;
    }
    out.track_output = bool_or(tag, "TrackOutput", true);
    out.last_output.clear();
    if (out.track_output && !text_of(tag.get("LastOutput"), out.last_output)) {
        why = "Names with parts of a text this server does not read";
        return false;
    }
    out.update_last_execution = bool_or(tag, "UpdateLastExecution", true);
    out.last_execution = out.update_last_execution ? long_or(tag, "LastExecution", -1) : -1;
    out.powered = bool_or(tag, "powered", false);
    out.condition_met = bool_or(tag, "conditionMet", false);
    return true;
}

// BaseCommandBlock.save: Command, SuccessCount, CustomName (its caller's to write), TrackOutput, LastOutput (while it tracks it),
// UpdateLastExecution, LastExecution (while it updates it, and there is one).
void Game::write_base_command_block(const CommandBlockState& c, nbt::Writer& w) {
    w.put_string("Command", c.command);
    w.put_int("SuccessCount", c.success);
    w.put_byte("TrackOutput", c.track_output);
    if (c.track_output && !c.last_output.empty())
        w.put_raw("LastOutput", static_cast<nbt::Type>(c.last_output[0]), {c.last_output.data() + 1, c.last_output.size() - 1});
    w.put_byte("UpdateLastExecution", c.update_last_execution);
    if (c.update_last_execution && c.last_execution != -1) w.put_long("LastExecution", c.last_execution);
}

// CommandBlockEntity.saveAdditional: that, then powered, conditionMet, auto.
void Game::write_command_block(const CommandBlockState& c, nbt::Writer& w) const {
    write_base_command_block(c, w);
    if (!c.custom_name.empty())
        w.put_raw("CustomName", static_cast<nbt::Type>(c.custom_name[0]), {c.custom_name.data() + 1, c.custom_name.size() - 1});
    w.put_byte("powered", c.powered);
    w.put_byte("conditionMet", c.condition_met);
    w.put_byte("auto", c.automatic);
}

// Its record's tag: what it saves and its components - written as it is when its chunk is (it runs every tick).
void Game::command_block_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    const CommandBlockState* c = const_cast<Game*>(this)->command_block_of(gadget);
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (c) write_command_block(*c, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// A command block's own tag, loaded where a command, a file or a stack says (setAutomatic as loadAdditional runs it:
// with the block in the world, a block that becomes automatic is ticked).
void Game::load_command_block(BlockPos pos, nbt::Tag tag, bool in_world) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    CommandBlockState* c = command_block_of(ref->data);
    if (!c) return;
    std::string why;
    if (!read_command_block_tag(tag, *c, why)) return;
    command_block_set_automatic(pos, bool_or(tag, "auto", false), in_world);
}

// CommandBlockEntity.applyImplicitComponents: its name is the stack's - and the rest of the stack's patch its
// components.
void Game::command_block_from_stack(BlockPos pos, const ItemStack& stack) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 gadget = ref->data;
    CommandBlockState* c = command_block_of(gadget);
    if (!c) return;
    c->custom_name.clear();
    if (const item::Patches::Found name = item::effective(stack, comp::kCustomName); name.state == item::Patches::State::kSet)
        c->custom_name.assign(name.value.begin(), name.value.end());
    base::ByteBuf rest, map;
    nbt::Writer w(rest), mw(map);
    w.root(nbt::kCompound);
    u32 components = 0;
    if (stack.patch()) {
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            const bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState || e.type == comp::kCustomName;
            if (e.removed || taken || item::transient(e.type)) continue;
            item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                               item::component_name(e.type));
            ++components;
        }
    }
    if (components) {
        mw.end_compound();
        w.put_raw("components", nbt::kCompound, {map.data, map.len});
    }
    w.end_compound();
    drop_kept(gadgets_[gadget].keep);
    if (components) gadgets_[gadget].keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(pos.x, pos.z);
}

// ---------------------------------------------------------------------------- what it says

CommandBlockState* Game::command_block_of(const cmd::Source& source) {
    if (source.told == cmd::Source::kCart) {
        const u32 row = ents_.resolve(source.ear);
        Cart* const cart = row == kNone ? nullptr : carts_.find(ents_.slot[row]);
        return cart ? cart->command.get() : nullptr;
    }
    if (source.block == cmd::kNone || source.home != dimension_) return nullptr;
    const world::BlockEntityRef* ref = world_.block_entity(source.block_x, source.block_y, source.block_z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || ref->data != source.block) return nullptr;  // (it is gone: the block it was)
    return command_block_of(ref->data);
}

// BaseCommandBlock.getName: its name, or "@" - or what it was called when its command began, of one that has gone since. (A cart
// is called as any entity is: CommandSourceStack(..., Entity).)
text::Text Game::command_block_name(const cmd::Source& source) {
    if (const CommandBlockState* c = command_block_of(source); c && !c->custom_name.empty())
        return text::Text::encoded(c->custom_name);
    return text::Text::literal(source.name);
}

// CloseableCommandBlockSource.sendSystemMessage: "[HH:mm:ss] " - the time where the server is - and the message, as
// its LastOutput; then onUpdated - "sendBlockUpdated(pos, state, state, 3)": its block is sent again to whoever sees it
// (its block entity has no update packet: the state alone); a cart's viewers are told what it runs and what it said.
void Game::command_block_said(const cmd::Source& source, const text::Text& message) {
    CommandBlockState* c = command_block_of(source);
    if (!c) return;
    std::tm now{};
    base::local_time(std::time(nullptr), now);
    char stamp[16];
    std::snprintf(stamp, sizeof stamp, "[%02d:%02d:%02d] ", now.tm_hour, now.tm_min, now.tm_sec);
    text::Text said = text::Text::literal(stamp);
    said.append(message);
    base::ByteBuf bytes;
    said.encode(bytes);
    c->last_output.assign(bytes.data, bytes.data + bytes.len);
    if (source.told == cmd::Source::kCart) return show_cart_command(ents_.resolve(source.ear));
    world_.mark_dirty(source.block_x, source.block_z);
    world_.block_changed(source.block_x, source.block_y, source.block_z);
}

// ---------------------------------------------------------------------------- what runs it

// CommandBlockEntity.scheduleTick: markConditionMet, and its block's tick in one.
void Game::command_block_schedule(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kCommandBlock) return;
    command_block_condition(pos);
    schedule_tick(pos, state, 1);
}

// CommandBlockEntity.setAutomatic: one that becomes automatic, unpowered and not of a chain is ticked - where it is in
// the world (`in_world`: vanilla's "level != null").
void Game::command_block_set_automatic(BlockPos pos, bool automatic, bool in_world) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    CommandBlockState* c = command_block_of(ref->data);
    if (!c) return;
    const bool was = c->automatic;
    c->automatic = automatic;
    if (!was && automatic && !c->powered && in_world && mode_of(world_.block(pos.x, pos.y, pos.z)) != Mode::kSequence)
        command_block_schedule(pos);
}

// CommandBlockEntity.markConditionMet: met - unless it is conditional, and the block behind it is no command block
// whose last run succeeded.
bool Game::command_block_condition(BlockPos pos) {
    CommandBlockState* c = command_block_at(pos);
    if (!c) return false;
    c->condition_met = true;
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (conditional_of(state)) {
        const u32 behind = world::opposite(facing_of(state));
        const BlockPos at{pos.x + world::kStepX[behind], pos.y + world::kStepY[behind], pos.z + world::kStepZ[behind]};
        const bool block = world::block_info_of(world_.block(at.x, at.y, at.z)).kind == block_kind::kCommandBlock;
        const CommandBlockState* other = block ? command_block_at(at) : nullptr;
        c = command_block_at(pos);
        c->condition_met = other && other->success > 0;
    }
    return c->condition_met;
}

// BaseCommandBlock.performCommand: not twice in a tick; "Searge"; else its command, from a source of its own -
// counting what succeeded - where command_blocks_work holds. False: it ran in this tick already.
template <class State, class From>
bool Game::perform_command(State&& state, From&& source_of) {
    CommandBlockState* c = state();
    if (!c) return false;
    const i64 now = static_cast<i64>(time_);
    if (now == c->last_execution) return false;
    if (equals_ignore_case(c->command, "Searge")) {
        base::ByteBuf bytes;
        text::Text::literal("#itzlipofutzli").encode(bytes);
        c->last_output.assign(bytes.data, bytes.data + bytes.len);
        c->success = 1;
        return true;
    }
    c->success = 0;
    if (command_blocks_work_ && !c->command.empty()) {
        c->last_output.clear();
        // createCommandSourceStack: a game master's, in this level.
        cmd::Source source;
        source.level = cmd::kGamemasters;
        source.dimension = static_cast<u8>(dimension_);
        source_of(*c, source);
        // "Objects.requireNonNullElse(commandSource, CommandSource.NULL)": it hears itself (CloseableCommandBlockSource) only
        // while it tracks its output.
        if (!c->track_output) source.told = cmd::Source::kNobody;
        // performPrefixedCommand: a slash in front is no part of the command.
        std::string_view line = c->command;
        if (line.starts_with('/')) line.remove_prefix(1);
        const i32 succeeded = run_command(source, line, true, &c->read).count;
        c = state();  // (what the command did may have moved the entries - or taken it away)
        if (!c) return true;
        // (its callback: "if (success) successCount++", once for each source of a line that has forked - of what the command
        // itself may have set: a /setblock of its own block)
        c->success = java_add(c->success, succeeded);
    }
    c->last_execution = c->update_last_execution ? now : -1;
    return true;
}

bool Game::command_block_perform(BlockPos pos) {
    const bool ran =
        perform_command([&] { return command_block_at(pos); },
                        [&](const CommandBlockState& c, cmd::Source& source) {
                            // Its middle, turned as it faces, by its name.
                            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
                            source.x = pos.x + 0.5, source.y = pos.y + 0.5, source.z = pos.z + 0.5;
                            source.yaw = y_rot(facing_of(world_.block(pos.x, pos.y, pos.z)));
                            source.pitch = 0.0f;
                            source.name = c.custom_name.empty() ? std::string("@") : text::Text::encoded(c.custom_name).plain();
                            source.told = cmd::Source::kBlock;
                            source.block = ref->data;
                            source.home = static_cast<u8>(dimension_);
                            source.block_x = pos.x, source.block_y = pos.y, source.block_z = pos.z;
                        });
    if (ran) world_.mark_dirty(pos.x, pos.z);
    return ran;
}

// ...of a cart: "new CommandSourceStack(source, position(), getRotationVector(), level, GAMEMASTER, server, this$0)".
bool Game::command_cart_perform(u32 slot) {
    const entity::Handle self = ents_.handle(ents_.by_slot(slot));
    return perform_command(
        [&]() -> CommandBlockState* {
            Cart* const cart = ents_.resolve(self) == kNone ? nullptr : carts_.find(slot);
            return cart ? cart->command.get() : nullptr;
        },
        [&](const CommandBlockState&, cmd::Source& source) {
            const u32 row = ents_.by_slot(slot);
            source.x = ents_.x[row], source.y = ents_.y[row], source.z = ents_.z[row];
            source.yaw = ents_.yaw[row], source.pitch = ents_.pitch[row];
            source.told = cmd::Source::kCart;
            source.ear = source.entity = self;
            source.uuid = ents_.uuid[row];
        });
}

// CommandBlock.executeChain: the chain command blocks ahead, one after another as each faces, as long as each is one -
// at most max_command_sequence_length of them ("while (maxIterations-- > 0)").
void Game::command_block_chain(BlockPos pos, u32 direction) {
    i32 left = max_command_sequence_length_;
    BlockPos at = pos;
    while (left-- > 0) {
        at = {at.x + world::kStepX[direction], at.y + world::kStepY[direction], at.z + world::kStepZ[direction]};
        const BlockState state = world_.block(at.x, at.y, at.z);
        if (world::block_of(state) != world::block_of(gen::block::kChainCommandBlock)) break;
        CommandBlockState* c = command_block_at(at);
        if (!c || mode_of(state) != Mode::kSequence) break;
        if (c->powered || c->automatic) {
            if (command_block_condition(at)) {
                if (!command_block_perform(at)) break;
                update_neighbour_for_output_signal(at, world::block_of(state));
            } else if (conditional_of(state)) {
                if (CommandBlockState* again = command_block_at(at)) again->success = 0;
            }
        }
        direction = facing_of(state);
    }
    if (left <= 0)  // (of one that ends where the last that may run stands, too)
        LOG_WARN("Command Block chain tried to execute more than %d steps!", std::max(max_command_sequence_length_, 0));
}

// CommandBlock.tick: what its mode does with a tick it was given - and the comparators told.
void Game::command_block_tick(BlockState state, BlockPos pos) {
    CommandBlockState* c = command_block_at(pos);
    if (!c) return;
    const bool command_set = !c->command.empty();
    const Mode mode = mode_of(state);
    const bool was_met = c->condition_met;
    const auto execute = [&] {       // CommandBlock.execute
        const InOneGo chain(*this);  // (what one of them needs of another dimension stands for the rest of the chain)
        if (command_set) {
            command_block_perform(pos);
        } else if (CommandBlockState* now = command_block_at(pos)) {
            now->success = 0;
        }
        command_block_chain(pos, facing_of(state));
    };
    if (mode == Mode::kAuto) {
        command_block_condition(pos);
        if (was_met)
            execute();
        else if (conditional_of(state))
            c->success = 0;
        if (CommandBlockState* now = command_block_at(pos); now && (now->powered || now->automatic))
            schedule_tick(pos, world_.block(pos.x, pos.y, pos.z), 1);
    } else if (mode == Mode::kRedstone) {
        if (was_met)
            execute();
        else if (conditional_of(state))
            c->success = 0;
    }
    update_neighbour_for_output_signal(pos, world::block_of(state));
}

// CommandBlock.neighborChanged -> setPoweredAndUpdate: a signal that comes or goes; one that comes to a block that
// waits for one (neither automatic nor of a chain) runs it at the next tick.
void Game::command_block_powered(BlockPos pos, bool powered) {
    CommandBlockState* c = command_block_at(pos);
    if (!c || c->powered == powered) return;
    c->powered = powered;
    world_.mark_dirty(pos.x, pos.z);
    if (!powered || c->automatic || mode_of(world_.block(pos.x, pos.y, pos.z)) == Mode::kSequence) return;
    command_block_schedule(pos);
}

void Game::command_block_neighbor_changed(BlockState state, BlockPos pos) {
    (void)state;
    block_entity_at(pos);
    command_block_powered(pos, has_neighbour_signal(pos));
}

// ---------------------------------------------------------------------------- placed, clicked, set

// CommandBlock.getStateForPlacement: facing away from where its placer looks most - by a game master alone
// (GameMasterBlockItem).
BlockState Game::command_block_for_placement(u32 pi, const BlockInfo& block) const {
    u32 dirs[6];
    nearest_looking_directions(pi, dirs);
    return static_cast<BlockState>(block.first_state + kConditionalStride + facing_index(world::opposite(dirs[0])));
}

// CommandBlock.setPlacedBy: one whose stack holds no block entity data tracks its output by send_command_feedback,
// and is automatic by its block - then it takes the signal that is there.
void Game::command_block_placed_by(BlockPos pos, bool with_data) {
    CommandBlockState* c = command_block_at(pos);
    if (!c) return;
    if (!with_data) {
        c->track_output = send_command_feedback_;
        command_block_set_automatic(pos, mode_of(world_.block(pos.x, pos.y, pos.z)) == Mode::kSequence, true);
    }
    command_block_powered(pos, has_neighbour_signal(pos));
}

// CommandBlock.useWithoutItem: a game master is sent what it holds (ServerPlayer.openCommandBlock:
// ClientboundBlockEntityDataPacket of saveCustomOnly), and its client opens the screen by itself.
Game::Used Game::use_command_block(u32 pi, BlockPos pos, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand || !game_master(pi)) return Used::kPass;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return Used::kPass;
    const CommandBlockState* c = command_block_of(ref->data);
    if (!c) return Used::kPass;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_command_block(*c, w);
    w.end_compound();
    send(pi, cb::BlockEntityData{pos.x, pos.y, pos.z, ref->type, {tag.data, tag.len}});
    return Used::kSuccess;
}

// handleSetCommandBlock: what a game master's screen says - the mode its block is to be (the block, kept facing as it
// faced; the same block entity in it), whether it is conditional, its command, whether it tracks its output, whether
// it is automatic.
void Game::on_set_command_block(u32 pi, const sb::SetCommandBlock& p) {
    if (!game_master(pi)) return system_message(pi, text::Text::translatable("advMode.notAllowed"));
    const BlockPos pos = p.pos;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !command_block_of(ref->data)) return;
    const BlockState current = world_.block(pos.x, pos.y, pos.z);
    const Mode old_mode = mode_of(current);
    const Mode mode = static_cast<Mode>(p.mode);
    const u32 block = mode == Mode::kSequence ? gen::block::kChainCommandBlock
                      : mode == Mode::kAuto   ? gen::block::kRepeatingCommandBlock
                                              : gen::block::kCommandBlock;
    const BlockState wanted =
        static_cast<BlockState>(world::block_info(world::block_of(block)).first_state + (p.conditional ? 0 : kConditionalStride) +
                                facing_index(facing_of(current)));
    if (wanted != current) {
        // "level.setBlock(pos, state, 2)", and the block entity put back into it: what it was is kept.
        const CommandBlockState kept = *command_block_of(ref->data);
        u32 kept_tag = gadgets_[ref->data].keep;
        gadgets_[ref->data].keep = kNone;
        set_block(pos, wanted, kUpdateClients);
        if (CommandBlockState* now = command_block_at(pos)) {
            const u32 gadget = now->gadget;
            *now = kept;
            now->gadget = gadget;
            drop_kept(gadgets_[gadget].keep);
            gadgets_[gadget].keep = kept_tag;
        } else {
            drop_kept(kept_tag);
        }
    }
    CommandBlockState* c = command_block_at(pos);
    if (!c) return;
    c->command = std::string(p.command);  // setCommand: and nothing succeeded yet
    c->success = 0;
    c->track_output = p.track_output;
    if (!p.track_output) c->last_output.clear();
    world_.mark_dirty(pos.x, pos.z);
    command_block_set_automatic(pos, p.automatic, true);
    if (command_blocks_work_) world_.block_changed(pos.x, pos.y, pos.z);  // onUpdated (where command blocks work)
    if (mode != old_mode)
        if (CommandBlockState* now = command_block_at(pos);  // onModeSwitch
            now && mode == Mode::kAuto && (now->powered || now->automatic))
            command_block_schedule(pos);
    if (p.command.empty()) return;
    system_message(pi,
                   text::Text::translatable(command_blocks_work_ ? "advMode.setCommand.success" : "advMode.setCommand.disabled")
                       .arg(text::Text::literal(p.command)));
}

// handleSetCommandMinecart: what a game master's screen says of a cart - its command and whether it tracks its output; what it
// shows of the two follows where command blocks work (onUpdated).
void Game::on_set_command_minecart(u32 pi, const sb::SetCommandMinecart& p) {
    if (!game_master(pi)) return system_message(pi, text::Text::translatable("advMode.notAllowed"));
    const u32 row = named_by(pi, static_cast<i32>(p.entity));  // getCommandBlock: "level.getEntity(this.entity)"
    Cart* const cart = row == kNone ? nullptr : carts_.find(ents_.slot[row]);
    if (!cart || !cart->command) return;
    CommandBlockState& c = *cart->command;
    c.command = std::string(p.command);  // setCommand: and nothing succeeded yet
    c.success = 0;
    c.track_output = p.track_output;
    if (!p.track_output) c.last_output.clear();
    if (command_blocks_work_) show_cart_command(row);
    if (p.command.empty()) return;
    system_message(pi,
                   text::Text::translatable(command_blocks_work_ ? "advMode.setCommand.success" : "advMode.setCommand.disabled")
                       .arg(text::Text::literal(p.command)));
}

// The command block at a place - of the game's, alive - or none.
CommandBlockState* Game::command_block_at(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return nullptr;
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind != block_kind::kCommandBlock) return nullptr;
    return command_block_of(ref->data);
}

}  // namespace server
