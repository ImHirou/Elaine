// SPDX-License-Identifier: GPL-3.0-or-later
// Commands: who may run them, what running one means here, and the server's own - written
// against the same registration a plugin will use (server/commands/command.hpp).
//
// The rules are vanilla's, read from the 26.4 jar; each function names what it follows:
//   Commands (performCommand, finishParsing, sendCommands), CommandSourceStack (sendSuccess,
//   sendFailure, broadcastToAdmins), ServerGamePacketListenerImpl (handleChatCommand,
//   tryHandleChat, detectRateSpam), PlayerList (op, deop, sendPlayerPermissionLevel),
//   ServerOpListEntry (server/access.*), EntitySelector (findEntities, findPlayers),
//   Entity / Player / ItemStack.getDisplayName, CommandResponseTracker,
//   and net.minecraft.server.commands: StopCommand, SetBlockCommand, FillCommand,
//   TeleportCommand, GiveCommand, PlaySoundCommand, StopSoundCommand, SummonCommand, KillCommand,
//   ListPlayersCommand, KickCommand, HelpCommand, ClearInventoryCommands,
//   SetSpawnCommand, SetWorldSpawnCommand, and the ones that talk: EmoteCommands, MsgCommand,
//   SayCommand, TeamMsgCommand (MessageArgument); TimeCommand; VersionCommand, SwingCommand, RotateCommand,
//   SpectateCommand, SetPlayerIdleTimeoutCommand, TransferCommand. (Others are in files of their own beside this one.)
// What each says, and to whom, was compared with a vanilla 26.3 server
// (tools/vanilla/command_probe.py).
//
// What is NOT here, by command (docs/architecture.md lists it with the reasons):
//   * /setblock, /fill: only blocks the server can simulate (rule 9: the placeable ones, air,
//     water and lava); no particles or sound of a destroyed block.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <type_traits>
#include <utility>

#include <yyjson.h>

#include "base/java_number.hpp"
#include "base/log.hpp"
#include "base/platform.hpp"
#include "crypto/auth.hpp"
#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "phys/mth.hpp"
#include "server/commands/access.hpp"
#include "server/commands/around.hpp"
#include "server/commands/assorted.hpp"
#include "server/commands/data_access.hpp"
#include "server/commands/execute_tree.hpp"
#include "server/commands/land.hpp"
#include "server/commands/perf.hpp"
#include "server/commands/run.hpp"
#include "server/commands/shown.hpp"
#include "server/commands/test.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/slots.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/packs/packs.hpp"
#include "server/records/scores.hpp"
#include "server/records/teams.hpp"
#include "server/world_border.hpp"
#include "text/component.hpp"
#include "text/nbt_text.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using cmd::Invocation;
using text::Color;
using text::Text;
using world::BlockState;

namespace {

constexpr u8 kEventPermissionLevel = 24;  // EntityEvent.PERMISSION_LEVEL_ALL; + the level
constexpr i32 kGiveMaxStacks = 100;       // GiveCommand.MAX_ALLOWED_ITEMSTACKS
// net.minecraft.world.entity.Relative, as the bits of player_position.
// SoundSource, by ordinal.
constexpr std::string_view kSoundSources = "master|music|record|weather|block|hostile|neutral|player|ambient|voice|ui";

Text tr(std::string_view key) { return Text::translatable(key); }

// Date.toString of an instant, as the JVM writes it: "EEE MMM dd HH:mm:ss zzz yyyy", in English, at the time of day
// where the server is (its default zone), with that zone's short name.
std::string java_date(i64 seconds) {
    static constexpr const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::tm t{};
    base::local_time(static_cast<std::time_t>(seconds), t);
    char zone[64];
    if (std::strftime(zone, sizeof zone, "%Z", &t) == 0) zone[0] = '\0';
    char out[128];
    std::snprintf(out, sizeof out, "%s %s %02d %02d:%02d:%02d %s %d", kDays[t.tm_wday], kMonths[t.tm_mon], t.tm_mday, t.tm_hour,
                  t.tm_min, t.tm_sec, zone, t.tm_year + 1900);
    return out;
}

// Level.isInSpawnableBounds(BlockPos.containing(x, y, z))
bool spawnable(double x, double y, double z) {
    const i32 bx = floor_int(x), by = floor_int(y), bz = floor_int(z);
    return by >= -20000000 && by < 20000000 && bx >= -30000000 && bz >= -30000000 && bx < 30000000 && bz < 30000000;
}

}  // namespace

// ---------------------------------------------------------------------------- who hears what

void cmd::Invocation::success(const text::Text& message, bool broadcast) {
    // (One of several games that run the line: what each says in the same words is said once.)
    if (UNLIKELY(part != nullptr)) return part->said.emplace_back(message, broadcast), void();
    game.command_success(source, message, broadcast);
}
bool cmd::Invocation::heard(bool broadcast) const { return part || game.command_heard(source, broadcast); }
i32 cmd::Invocation::fail(const text::Text& message) {  // CommandSourceStack.handleError
    failed = true;
    // (Whatever a handler fails of when the line has asked more than it may - nobody that a selector names, no such stack -, it
    // is that. Where nobody is told of it here Run::command tells, or Tables::Line.)
    static const Text kTooMuch = Text::literal(Game::Tables::kTooMuch);
    const bool spent = Game::Tables::come_to_an_end(game);
    const Text& says = UNLIKELY(spent) ? kTooMuch : message;
    if (UNLIKELY(part != nullptr)) {
        if (!part->has_fault) part->has_fault = true, part->fault = says;
    } else if (!forked && (!source.silent || UNLIKELY(traced))) {
        if (UNLIKELY(fault.has_value())) game.command_failure(source, *fault);  // (it has said two)
        fault = says;
    }
    if (UNLIKELY(spent) && !forked) game.loot_work_->told = true;
    return 0;
}

// ServerPlayer.createCommandSourceStack
cmd::Source Game::source_of(u32 pi) const {
    cmd::Source s;
    s.told = cmd::Source::kPlayer;
    s.entity = s.ear = ents_.handle(pi);
    s.uuid = s.ear_uuid = players_[pi].uuid;
    s.is_player = true;
    s.level = players_[pi].level;
    s.dimension = static_cast<u8>(dimension_);
    s.x = ents_.x[pi], s.y = ents_.y[pi], s.z = ents_.z[pi];
    s.yaw = ents_.yaw[pi], s.pitch = ents_.pitch[pi];
    return s;
}

// MinecraftServer.createCommandSourceStack: at the world's spawn, in the dimension that is in (findRespawnDimension), with every
// permission.
cmd::Source Game::console_source() const {
    cmd::Source s;
    s.level = cmd::kOwners;
    s.dimension = world_spawn_.dimension;
    const cb::SetDefaultSpawnPosition at = spawn_position();
    s.x = at.x, s.y = at.y, s.z = at.z;  // Vec3.atLowerCornerOf(getRespawnData().pos())
    s.name = "Server";
    return s;
}

// Who a line of the console is run by: the server's own, or RconConsoleSource.createCommandSourceStack - at the same x, y and z,
// but always in the overworld, with the same permissions, and called otherwise.
cmd::Source Game::console_source(const cmd::ConsoleLine& line) const {
    cmd::Source s = console_source();
    if (line.listener) {
        s.told = cmd::Source::kRemote;
        s.dimension = kOverworldDimension;  // "level = this.server.overworld()", wherever the spawn is
        s.name = "Rcon";
        s.listener = line.listener;
    }
    return s;
}

// CommandSourceStack.getEntity, where that is here - by its handle, which is nobody's in another dimension: a command may have
// removed it since it began.
u32 Game::entity_of(const cmd::Source& source) const { return source.entity ? ents_.resolve(source.entity) : kNone; }
// ...and getPlayer.
u32 Game::player_of(const cmd::Source& source) const {
    const u32 row = source.is_player ? entity_of(source) : kNone;
    return row < players_.size() ? row : kNone;
}
// Its entity is in another dimension.
bool Game::elsewhere(const cmd::Source& source) const {
    return source.entity != 0 && entity::handle_dimension(source.entity) != dimension_;
}
// The player that is told, if that one is here: by its UUID, where it has been in another dimension since the line began, and is
// another entity (a search ends later than its line).
u32 Game::told_row(const cmd::Source& source) {
    u32 row = ents_.resolve(source.ear);
    if (UNLIKELY(row == kNone)) row = ents_.find(source.ear_uuid);
    return row < players_.size() ? row : kNone;
}
// The dimension of who is told: this one, if that is nobody's, or nobody any more - the consoles hear every game.
u32 Game::told_in(const cmd::Source& source) {
    switch (source.told) {
        case cmd::Source::kPlayer: {
            if (LIKELY(told_row(source) != kNone)) return dimension_;
            const Roster::Row* const away = others_.who(source.ear_uuid);
            return away ? away->dimension : dimension_;
        }
        case cmd::Source::kCart: return entity::handle_dimension(source.ear);
        case cmd::Source::kBlock:
        case cmd::Source::kTrace: return source.home;
        default: return dimension_;
    }
}

// ServerPlayer.sendSystemMessage: nothing for someone who has the chat hidden, but for what goes
// above the hotbar (acceptsSystemMessages).
void Game::system_message(u32 pi, const Text& message, bool overlay) {
    if (chat_visibility_[pi] == sb::ClientInformation::kChatHidden && !overlay) return;
    text_scratch_.clear();
    message.encode(text_scratch_);
    // One that a command has just sent to another dimension is told behind what its arrival there sends - where
    // vanilla, which moves it in the same tick, says it: the answer of that command ("Teleported ...").
    if (UNLIKELY(dirty_[pi] & kLeaving)) {
        if (Departure* d = departure_of(pi)) {
            try_write_packet(d->after, players_[pi].threshold,
                             cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}, overlay});
            return;
        }
    }
    try_write_packet(out(pi), players_[pi].threshold, cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}, overlay});
}

// CommandSourceStack.sendSuccess: who is told is told - a player and a command block while the game rule
// send_command_feedback holds (acceptsSuccess), the console and the remote one always; with `broadcast`, so are the other
// operators - while that rule holds - and the log, while log_admin_commands does (broadcastToAdmins: "[Steve: Set the block at
// 1, 2, 3]", grey, italic: it names who runs the command, whoever typed it). A command block informs them only while
// command_block_output holds, the console while broadcast-console-to-ops says so, the remote one by broadcast-rcon-to-ops
// (shouldInformAdmins); one that keeps no output never.
bool Game::command_heard(const cmd::Source& source, bool broadcast) const {
    if (source.silent || source.told == cmd::Source::kNobody) return false;
    // (The consoles, here and outside, are told whatever the rule is.)
    // (...and so is a trace, "acceptsSuccess() { return true; }", which informs nobody else.)
    return broadcast || send_command_feedback_ || source.told == cmd::Source::kConsole || source.told == cmd::Source::kRemote ||
           source.told == cmd::Source::kTrace;
}
void Game::command_success(const cmd::Source& source, const Text& message, bool broadcast) {
    using cmd::Source;
    if (source.silent || source.told == Source::kNobody) return;
    if (UNLIKELY(told_in(source) != dimension_)) return tell_elsewhere({source, Said::kSuccess, broadcast, message});
    if (UNLIKELY(source.told == Source::kTrace)) return run_->to_the_trace(source, message);
    const bool block = source.told == Source::kBlock || source.told == Source::kCart;
    u32 heard = kNone;  // the row of the player that is told
    if (block) {
        if (send_command_feedback_) command_block_said(source, message);
    } else if (source.told == Source::kRemote) {
        if (source.listener) source.listener->hear(message);  // (none: it has had its answer - TestRunner::begin)
    } else if (source.told == Source::kConsole) {
        LOG_INFO("%s", message.plain().c_str());
    } else if (heard = told_row(source); heard != kNone && send_command_feedback_) {
        system_message(heard, message);
    }
    // CommandSource.shouldInformAdmins: a command block, the remote console, the console - and a player always does.
    const bool informs = block                             ? command_block_output_
                         : source.told == Source::kRemote  ? s_.broadcast_rcon_to_ops
                         : source.told == Source::kConsole ? s_.broadcast_console_to_ops || source.was_player
                                                           : true;
    if (!broadcast || !informs) return;
    Text admin = tr("chat.type.admin");
    admin.arg(shown_name(source)).arg(message).color(Color::kGray).italic();
    text_scratch_.clear();
    admin.encode(text_scratch_);
    scratch_.clear();
    const bool fits =
        try_write_packet(scratch_, s_.compression_threshold, cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}});
    if (send_command_feedback_ && fits) {
        for (u32 i = 0; i < players_.size(); ++i) {
            // "if (player.commandSource() != this.source && playerList.isOp(player.nameAndId()))"
            if (i == heard || chat_visibility_[i] == sb::ClientInformation::kChatHidden || find_op(players_[i].uuid) == kNone)
                continue;
            // (An operator this very command has sent to another dimension reads it there, behind its arrival:
            // in vanilla it is there already when the command says what it did.)
            Departure* gone = UNLIKELY(dirty_[i] & kLeaving) ? departure_of(i) : nullptr;
            (gone ? gone->after : out(i)).append(scratch_.data, scratch_.len);
        }
        tell_everyone(Tell::kOperators);  // (broadcastToAdmins: the operators of every level)
    }
    // ("if (this.source != this.server ...": the console has it already.)
    if (source.told != Source::kConsole && log_admin_commands_) LOG_INFO("%s", admin.plain().c_str());
}

// CommandSourceStack.sendFailure: the message in red - to a command block too (acceptsFailure), whatever the rules.
void Game::command_failure(const cmd::Source& source, const Text& message) {
    if (source.silent || source.told == cmd::Source::kNobody) return;
    if (UNLIKELY(told_in(source) != dimension_)) return tell_elsewhere({source, Said::kFailure, false, message});
    if (source.told == cmd::Source::kConsole || source.told == cmd::Source::kRemote)
        to_its_ear(source, message);  // (of a text that is only read as one)
    else
        to_its_ear(source, Text().append(message).color(Color::kRed));
}

// CommandSource.sendSystemMessage of who is told, who is here: a player as any system message, the console in its log, a command
// block in its LastOutput.
void Game::to_its_ear(const cmd::Source& source, const Text& message) {
    switch (source.told) {
        case cmd::Source::kNobody: break;
        case cmd::Source::kConsole: LOG_INFO("%s", message.plain().c_str()); break;
        case cmd::Source::kRemote:
            if (source.listener) source.listener->hear(message);
            break;
        case cmd::Source::kPlayer:
            if (const u32 row = told_row(source); row != kNone) system_message(row, message);
            break;
        case cmd::Source::kBlock:
        case cmd::Source::kCart: command_block_said(source, message); break;
        case cmd::Source::kTrace: run_->to_the_trace(source, message); break;
    }
}

// CommandSourceStack.sendSystemMessage: whatever the game rules say, and to who runs the command, if that is a player - who typed
// it hears nothing of it then ("player = getPlayer(); if (player != null) player.sendSystemMessage(message)").
void Game::command_message(const cmd::Source& source, const Text& message) {
    if (source.silent) return;
    if (UNLIKELY((source.is_player ? elsewhere(source) : told_in(source) != dimension_)))
        return tell_elsewhere({source, Said::kMessage, false, message});
    if (!source.is_player) return to_its_ear(source, message);
    if (const u32 pi = player_of(source); pi != kNone) system_message(pi, message);
}

// CommandSourceStack.sendChatMessage: to the same - as chat, or decorated as a system message to who is no player.
void Game::command_chat(const cmd::Source& source, const ChatMessage& m, u32 chat_type, const Text& name, const Text* target) {
    if (source.silent) return;
    if (!source.is_player) return command_message(source, decorate_chat(chat_type, name, target, chat_content(m)));
    if (UNLIKELY(elsewhere(source))) {
        Said said{source, Said::kChat, false, m.shown};
        said.sender = m.sender;
        said.proof = m.proof;
        said.decorated = m.decorated;
        said.chat_type = chat_type;
        said.content = m.content;
        said.name = name;
        if (target) said.has_target = true, said.target = *target;
        return tell_elsewhere(std::move(said));
    }
    if (const u32 pi = player_of(source); pi != kNone) send_chat(pi, m, chat_type, name, target);
}

// ---------------------------------------------------------------------------- what a source is called

void Game::remember(u32 row) {
    if (LIKELY(running_as_ == 0 && (!run_ || (!run_->running && !run_->begun)))) return;
    const entity::Store& e = ents_;
    const entity::Cold* const c = e.cold(row);
    const PoseSize size = size_of(row);
    Gone gone;
    gone.who = e.handle(row), gone.uuid = e.uuid[row];
    gone.x = e.x[row], gone.y = e.y[row], gone.z = e.z[row];
    gone.yaw = e.yaw[row], gone.pitch = e.pitch[row];
    gone.eyes = size.eyes, gone.width = size.width, gone.height = size.height;
    gone.type = e.type[row], gone.kind = kind_of(row), gone.team = team_of(row);
    if (row < players_.size()) gone.player = players_[row].name;
    if (c) gone.name = c->name, gone.tags = c->tags;
    gone_.add(std::move(gone));
}

// The entity of a source: here, gone, or asked of the game it is in. Nobody: nothing.
Game::Called Game::called(const cmd::Source& source) {
    if (const u32 row = entity_of(source); row != kNone) return {entity_name(row).plain(), display_name(row), size_of(row).eyes};
    if (const Gone* const gone = gone_.find(source.entity)) return called(*gone);
    CalledThere ask{&source, {}};
    if (elsewhere(source)) have(entity::handle_dimension(source.entity), &called_there, ask);
    return std::move(ask.called);
}
Game::Called Game::called(const Gone& gone) const {
    if (!gone.player.empty()) return {gone.player, player_display_name(gone.player, gone.uuid), gone.eyes};
    const Text name = name_as(gone.type, gone.kind, gone.name);
    return {name.plain(),
            name_in_team(team_at(gone.team), name)
                .hover_entity(world::entity_type_name(gone.type), gone.uuid, name)
                .insertion(text::uuid_string(gone.uuid)),
            gone.eyes};
}
void Game::called_there(Game& g, CalledThere& ask) { ask.called = g.called(*ask.source); }
void Game::block_called_there(Game& g, CalledThere& ask) { ask.called.shown = g.command_block_name(*ask.source); }

// CommandSourceStack.getTextName, getDisplayName: its own name, where it has one - a command block's is a component -, or its
// entity's, as that is called now.
std::string Game::text_name(const cmd::Source& source) { return source.name.empty() ? called(source).plain : source.name; }
Text Game::shown_name(const cmd::Source& source) {
    if (source.name.empty()) return called(source).shown;
    if (source.block != cmd::kNone) {
        CalledThere ask{&source, {}};
        if (have(source.home, &block_called_there, ask) && !ask.called.shown.empty()) return std::move(ask.called.shown);
    }
    return Text::literal(source.name);
}
// Entity.getEyeHeight() of who runs it; of nobody nought.
float Game::eyes_of(const cmd::Source& source) {
    const u32 row = entity_of(source);
    return row != kNone ? size_of(row).eyes : called(source).eyes;
}

// What a player decides the size of - a name, what a stack is - is in a line of chat for everyone who reads that, a name twice:
// as it is shown, and where it is pointed at. One of more than `most` bytes is left out of it, and so is one with more than
// kDeepInLine compounds and lists in one another: with those of the text around it a client might find more than 512, and
// closes its connection over that (NbtAccounter.pushDepth). (Vanilla says it all, and if a death's line fits no packet, another.)
constexpr u32 kDeepInLine = 256;
bool fits_a_line(std::span<const u8> tag, usize most) {
    if (tag.size() > most) return false;
    if (tag.size() < 4 * kDeepInLine) return true;  // (one level of a tag is four bytes at the least)
    nbt::Doc doc;
    return doc.parse(tag, nbt::Form::kNameless, {nbt::kUntrusted.quota, kDeepInLine}) == nbt::Error::kNone;
}
// (Fifty letters, which is what an anvil gives a name, each in a colour of its own, are a kilobyte and a half.)
constexpr usize kMostName = item::kHeavyPatchBytes;

// Player.getDisplayName, of one that is here or of the roster's row of one that is elsewhere: as its team shows it
// (PlayerTeam.formatNameForTeam), and a click suggests a whisper.
Text Game::player_display_name(const std::string& name, const Uuid& uuid) const {
    return name_in_team(team_at(team_of_player(name)), Text::literal(name))
        .suggest_command("/tell " + name + " ")
        .hover_entity("minecraft:player", uuid, Text::literal(name))
        .insertion(name);
}

// Entity.getName: its custom name, if a tag gave it one, or what its type is called.
Text Game::entity_name(u32 row) const {
    if (row < players_.size()) return Text::literal(players_[row].name);
    const entity::Cold* const c = ents_.cold(row);
    return name_as(ents_.type[row], kind_of(row), c ? std::span<const u8>(c->name) : std::span<const u8>());
}
u32 Game::kind_of(u32 row) const {
    switch (ents_.type[row]) {
        case entity_type::kItem: return ents_.item[row].item();
        case entity_type::kFallingBlock: return ents_.block_state[row];
        case entity_type::kVillager: {
            const entity::Cold* const c = ents_.cold(row);
            return c ? c->villager_profession : 0;
        }
        default: return 0;
    }
}
Text Game::name_as(u32 type, u32 kind, std::span<const u8> custom_name) {
    if (!custom_name.empty() && fits_a_line(custom_name, kMostName)) return Text::encoded(custom_name);
    // EntityType.getDescription: "entity.minecraft.zombie"; an item entity is named after its stack.
    std::string key;
    if (type == entity_type::kItem) {
        key = world::item_text_key(kind);
    } else if (type == entity_type::kVillager) {
        // Villager.getTypeName: its trade's ("entity.minecraft.villager.none", of one that has none).
        const std::string_view trade = gen::villager_profession::kNames[kind];
        key = "entity.minecraft.villager.";
        key += trade.substr(trade.find(':') + 1);
    } else {
        key = "entity.";
        key += world::entity_type_name(type);
        std::replace(key.begin(), key.end(), ':', '.');
    }
    Text name = tr(key);
    if (type == entity_type::kFallingBlock) {
        // FallingBlockEntity.getTypeName: "Falling %s", of the block it is (Block.getName).
        std::string block = "block.";
        block += world::block_name(world::block_of(static_cast<BlockState>(kind)));
        std::replace(block.begin(), block.end(), ':', '.');
        name = tr("entity.minecraft.falling_block_type").arg(tr(block));
    }
    return name;
}

// Entity.getDisplayName: the name as its team shows it, with what a click on it does. A player's suggests a whisper; anything
// else shows what it is.
Text Game::display_name(u32 row) const {
    const Uuid uuid = ents_.uuid[row];
    if (row < players_.size()) return player_display_name(players_[row].name, uuid);
    Text name = entity_name(row);
    return name_in_team(team_at(team_of(row)), name)
        .hover_entity(world::entity_type_name(ents_.type[row]), uuid, name)
        .insertion(text::uuid_string(uuid));
}

// ItemStack.getHoverName: the custom name - a written book's title is one - or the item's (Item.getName:
// its ITEM_NAME component, or what its class makes of the stack). `custom`: it is the stack's CUSTOM_NAME.
Text item_hover_name(const ItemStack& stack, bool* custom_name) {
    namespace component = item::component;
    const item::Patches& store = item::patches();
    const auto patched = [&](u32 type) { return stack.patch() ? store.find(stack.patch(), type) : item::Patches::Found{}; };
    const auto custom = patched(component::kCustomName), named = patched(component::kItemName);
    const bool has_custom = custom.state == item::Patches::State::kSet;
    if (custom_name) *custom_name = has_custom;
    const std::string title = has_custom ? std::string() : item::book_title(stack);
    std::string whose;
    const std::string computed = item::computed_name_key(stack, &whose);
    return has_custom                                      ? Text::encoded(custom.value)
           : !title.empty()                                ? Text::literal(title)
           : !computed.empty() && !whose.empty()           ? tr(computed).arg(whose)
           : !computed.empty()                             ? tr(computed)
           : named.state == item::Patches::State::kSet     ? Text::encoded(named.value)
           : named.state == item::Patches::State::kRemoved ? Text()
                                                           : tr(world::item_text_key(stack.item()));
}

// ItemStack.getDisplayName: "[Stone]" - its custom name in italics, if it has one - in the
// colour of its rarity, showing the stack when pointed at.
Text Game::item_display_name(const ItemStack& stack, usize most) {
    static constexpr Color kRarity[] = {Color::kWhite, Color::kYellow, Color::kAqua, Color::kLightPurple};  // Rarity.color
    namespace component = item::component;
    const item::Patches& store = item::patches();
    const auto patched = [&](u32 type) { return stack.patch() ? store.find(stack.patch(), type) : item::Patches::Found{}; };
    const auto shown_whole = [&](u32 type) {
        const auto name = patched(type);
        return name.state != item::Patches::State::kSet || fits_a_line(name.value, kMostName);
    };
    bool has_custom = false;
    Text hover = Text().append(shown_whole(component::kCustomName) && shown_whole(component::kItemName)
                                   ? item_hover_name(stack, &has_custom)
                                   : tr(world::item_text_key(stack.item())));
    if (has_custom) hover.italic();
    Text shown = tr("chat.square_brackets").arg(std::move(hover));
    if (stack.empty()) return shown;
    // getRarity: the component, raised by an enchantment.
    u32 rarity = world::item_rarity(stack.item());
    if (const auto r = patched(component::kRarity); r.state == item::Patches::State::kSet) rarity = r.value[0];
    if (stack.enchanted()) rarity = rarity < 2 ? 2 : rarity == 2 ? 3 : rarity;
    shown.color(kRarity[rarity]);
    // (A heavy stack is shown without its components: as a tag they are several times its size,
    // and a line of chat goes to everyone. So is one that is light and comes to more than `most` as a tag.)
    base::ByteBuf components;
    if (stack.patch() && !item::heavy_bytes(stack)) item::patch_to_wire_nbt(stack.patch(), components);
    if (components.len == 0 || !fits_a_line({components.data, components.len}, most))
        return std::move(shown).hover_item(world::item_name(stack.item()), stack.count());
    return std::move(shown).hover_item(world::item_name(stack.item()), stack.count(), {components.data, components.len});
}

// ServerCommonPacketListenerImpl.disconnect: it is told why, and its connection closes behind that. (Until 26.4 it also left the
// world on the spot: "this.server.executeBlocking(this.connection::handleDisconnection)".) A second word would reach nobody.
void Game::kick(u32 pi, const Text& reason) {
    if (UNLIKELY(players_[pi].put_out)) return;
    tell_to_go(pi, reason);
    players_[pi].put_out = true;
    slot_to_player_[players_[pi].reactor][players_[pi].slot] = kNone;
    put_out_.push_back(ents_.handle(pi));
}

// ServerConnectionListener.tick, of a connection that is closed: "connection.handleDisconnection()". Vanilla's closes on a
// thread of its own, as a rule before the tick that it was told to go in comes to it: so its player is there for whatever else
// that tick's packets and commands do - the answer to a `/kick` comes before "left the game" -, and gone at its end. Here it is
// that always; and whoever is put out behind the connections' tick goes as the loop ends, not with the next.
void Game::let_go() {
    for (usize i = 0; i < put_out_.size(); ++i)
        if (const u32 pi = ents_.resolve(put_out_[i]); pi < players_.size() && players_[pi].put_out) remove_player(pi);
    put_out_.clear();
}

void Game::tell_to_go(u32 pi, const Text& reason) {
    Player& p = players_[pi];
    LOG_INFO("%s kicked: %s", p.name.c_str(), reason.plain().c_str());
    text_scratch_.clear();
    reason.encode(text_scratch_);
    send(pi, cb::DisconnectComponent{{text_scratch_.data, text_scratch_.len}});
    base::ByteBuf* b = out_[pi];
    b->tag = net::buf_tag(owner_);
    post(p.reactor, {p.slot, p.gen, net::OutKind::SendClose, 0, b});
    out_[pi] = pool_.get(kOutInitial);  // (the reactor owns the socket until its Leave record arrives)
}

// ---------------------------------------------------------------------------- running a line

// handleChatCommand / handleSignedChatCommand -> tryHandleChat, performUnsignedChatCommand /
// performSignedChatCommand, detectCommandRateSpam.
void Game::on_chat_command(u32 pi, const sb::ChatCommand& c) {
    chat::SeenIds seen;
    if (c.is_signed && !chat_seen(pi, c.last_seen, seen)) return;
    if (!chat_allowed(c.command)) {
        kick(pi, tr("multiplayer.disconnect.illegal_characters"));
        return;
    }
    acted(pi);  // tryHandleChat
    const entity::Handle who = ents_.handle(pi);
    if (UNLIKELY(jumps_wait_)) run_waiting_jumps();  // (teleport_to_entity: they were asked for before this)
    // A copy: running it may send large packets, and the command is a view into the inflate buffer.
    const std::string line(c.command);
    LOG_DEBUG("%s: /%s", players_[pi].name.c_str(), line.c_str());
    cmd::Source source = source_of(pi);
    bool may = true;
    if (c.is_signed) {
        may = sign_arguments(pi, c, line, seen, source);
    } else if (enforces_secure_profile() && !signable(line, source.level).empty()) {
        LOG_WARN("Received unsigned command packet from %s, but the command requires signable arguments: %s",
                 players_[pi].name.c_str(), line.c_str());
        system_message(pi, tr("chat.disabled.invalid_command_signature").color(Color::kRed));
        may = false;
    }
    if (may && !Packs::waits(*this, source, line)) Packs::run_typed(*this, source, line, tick_ms_);
    // The command may have removed players - this one among them.
    pi = ents_.resolve(who);
    if (pi < players_.size()) detect_spam(pi, false);
}

// DedicatedServer.handleConsoleInputs: what was typed on stdin since the last tick - which the hub
// reads, and mails to the overworld's game (read_mail) - and what came by RCON (DedicatedServer.runCommand).
void Game::run_console() {
    if (UNLIKELY(!packs_->lines.empty())) Packs::run_lines(*this);
    if (UNLIKELY(packs_->telling)) Packs::tell_some(*this);
    if (LIKELY(console_lines_.empty())) return;
    const InOneGo whole(*this);  // (another dimension that one of these needs stands until the last of them is done)
    // (A line may be `/stop`, or anything else: the list is this function's own while it runs.)
    std::vector<cmd::ConsoleLine> lines;
    lines.swap(console_lines_);
    for (cmd::ConsoleLine& line : lines) {
        std::string_view command = line.line;
        if (command.starts_with('/')) command.remove_prefix(1);  // Commands.trimOptionalPrefix
        const cmd::Source source = console_source(line);
        if (!Packs::waits(*this, source, command)) Packs::run_typed(*this, source, command, tick_ms_);
        line.listener.reset();  // (it is not told later than its line is done, for the lines behind it)
    }
}

// Commands.sendCommands: the tree as far as this player may use it. One encoding per level.
void Game::send_commands(u32 pi) {
    const u8 level = players_[pi].level;
    base::ByteBuf& frame = command_frames_[level];
    if (command_frames_version_[level] != commands_.version()) {
        base::ByteBuf body;
        commands_.encode_tree(level, body);
        frame.clear();
        frame_raw(frame, s_.compression_threshold, {body.data, body.len});
        command_frames_version_[level] = commands_.version();
    }
    out(pi).append(frame.data, frame.len);
}

// PlayerList.sendPlayerPermissionLevel: the client is told its level (it decides what the
// client offers: the game mode switcher, command blocks), then the commands that go with it.
void Game::send_permission_level(u32 pi) {
    send(pi, cb::EntityEvent{ents_.net_id(pi), static_cast<u8>(kEventPermissionLevel + players_[pi].level)});
    send_commands(pi);
}

// ---------------------------------------------------------------------------- operators

u32 Game::find_op(Uuid uuid) const {
    for (u32 i = 0; i < ops_.size(); ++i)
        if (ops_[i].uuid == uuid) return i;
    return kNone;
}

// ServerOpList.add / remove, by `/op` and `/deop` here: this game's list at once - the next command
// asks it - and the hub is told, which writes ops.json and tells the other games. False: nothing changed.
bool Game::set_op(Uuid uuid, std::string_view name, bool op) {
    if (op == (find_op(uuid) != kNone)) return false;
    OpValue value{};
    value.op = op;
    value.level = static_cast<u8>(s_.op_permission_level);
    apply_op(uuid, name, value);
    u8 bytes[sizeof value + 200];
    name = name.substr(0, 200);
    std::memcpy(bytes, &value, sizeof value);
    if (!name.empty()) std::memcpy(bytes + sizeof value, name.data(), name.size());
    tell_hub(Setting::kOperator, {bytes, sizeof value + name.size()}, uuid);
    return true;
}

// ...and as every game applies it: the list, and whoever it is, if it is here (PlayerList.sendPlayerPermissionLevel).
void Game::apply_op(Uuid uuid, std::string_view name, const OpValue& value) {
    std::erase_if(ops_, [&](const Op& op) { return op.uuid == uuid; });
    if (value.op) ops_.push_back({uuid, std::string(name), value.level, value.bypasses_player_limit != 0});
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!(players_[pi].uuid == uuid)) continue;
        players_[pi].level = value.op ? value.level : static_cast<u8>(cmd::kAll);
        send_permission_level(pi);
    }
}

// ---------------------------------------------------------------------------- who a selector names

bool Game::nobody_called(std::string_view name) {
    const auto hash = [](std::string_view s) {
        u32 h = 2166136261u;  // (FNV-1a)
        for (const char c : s) h = (h ^ static_cast<u8>(c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
        h ^= h >> 15;
        return h ? h : 1;
    };
    if (UNLIKELY(called_as_of_[0] != people_changes_ || called_as_of_[1] != others_.changes())) {
        called_as_of_[0] = people_changes_, called_as_of_[1] = others_.changes();
        called_online_.assign(std::bit_ceil((players_.size() + others_.count()) * 2 + 1), 0);
        const auto put = [&](std::string_view who) {
            const usize mask = called_online_.size() - 1;
            const u32 h = hash(who);
            usize at = h & mask;
            while (called_online_[at] != 0 && called_online_[at] != h) at = (at + 1) & mask;
            called_online_[at] = h;
        };
        for (const Player& p : players_) put(p.name);
        others_.each([&](const Roster::Row& row) { put(row.name); });
    }
    const usize mask = called_online_.size() - 1;
    const u32 h = hash(name);
    for (usize at = h & mask; called_online_[at] != 0; at = (at + 1) & mask)
        if (called_online_[at] == h) return false;
    return true;
}

// EntitySelector.findEntities / findPlayers: the entities, as slots, that `sel` names for this
// source at this moment.
void Game::select(const cmd::Selector& sel, const cmd::Source& source, bool players_only, std::vector<u32>& slots, bool unsorted,
                  bool one) {
    slots.clear();
    const u32 np = static_cast<u32>(players_.size());
    const bool players = players_only || !sel.includes_entities;
    if (sel.by_name) {  // PlayerList.getPlayerByName: whatever the case
        for (u32 pi = 0; pi < np && !nobody_called(sel.name); ++pi) {
            if (!same_name(players_[pi].name, sel.name)) continue;
            slots.push_back(ents_.slot[pi]);
            return;
        }
        return;
    }
    if (sel.by_uuid) {
        // Of players, PlayerList.getPlayer(uuid) - one that waits to come back from death too; else ServerLevel.getEntity(uuid).
        const u32 row = players ? ents_.find(sel.uuid) : entity_with(sel.uuid);
        if (row != kNone && (!players || row < np)) slots.push_back(ents_.slot[row]);
        return;
    }
    const Around around(sel, source);
    bool conditions = false;  // one of a pack's was asked
    const auto matches = [&](u32 row) {
        const bool is_player = row < np;
        const u32 type = ents_.type[row];
        if (sel.type != cmd::kNone && type != sel.type) return false;
        for (const cmd::Selector::Test& t : sel.tests) {
            bool is = true;
            switch (t.kind) {
                case cmd::Selector::Test::kName:  // Entity.getPlainTextName
                    is = is_player ? players_[row].name == t.text : entity_name(row).plain() == t.text;
                    break;
                case cmd::Selector::Test::kType: is = type == t.id; break;
                case cmd::Selector::Test::kTypeTag: is = std::find(t.ids.begin(), t.ids.end(), type) != t.ids.end(); break;
                case cmd::Selector::Test::kGamemode:  // a predicate only players pass, either way round
                    if (!is_player) return false;
                    is = t.id == static_cast<u32>(players_[row].mode);
                    break;
                // tag=x: it has the tag; tag=: it has none (Entity.getTags, which only a tag of NBT fills).
                case cmd::Selector::Test::kTag: {
                    const entity::Cold* c = ents_.cold(row);
                    is = t.text.empty() ? !c || c->tags.empty()
                                        : c && std::find(c->tags.begin(), c->tags.end(), t.text) != c->tags.end();
                    break;
                }
                // team=x: its team's name is that; team=: it is of none ("current == null ? "" : current.getName()").
                case cmd::Selector::Test::kTeam: is = team_name(team_of(row)) == t.text; break;
                case cmd::Selector::Test::kAlive: is = alive(row) && !(ents_.flags[row] & entity::flag::kGone); break;
                case cmd::Selector::Test::kNbt: {  // NbtUtils.compareNbt(tag, what the entity saves as, true)
                    base::ByteBuf saved;
                    nbt::Doc asked, actual;
                    is = save_entity(row, saved) == Saved::kOk &&
                         asked.parse(t.nbt, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                         actual.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                         nbt::matches(asked.root(), actual.root(), true);
                    break;
                }
                // "if (!(e instanceof ServerPlayer player)) return false", then every one that is named has to be as it is asked
                // for: of one that there is not, "return false".
                case cmd::Selector::Test::kAdvancements: {
                    if (!is_player || !has_.advancements) return false;  // (where there are none, nobody is as far as asked)
                    const Advancements& has = players_[row].records.advancements;
                    is = std::all_of(t.progress.begin(), t.progress.end(), [&](const cmd::Selector::Test::Progress& p) {
                        return p.number != advancement::kNone &&
                               (p.criterion ? has.met(p.number) : has.done(p.number)) == p.wanted;
                    });
                    break;
                }
                case cmd::Selector::Test::kPredicate:
                    conditions = true;
                    if (!Tables::selects(*this, t.text, t.inverted, row)) return false;
                    continue;
            }
            if (is == t.inverted) return false;
        }
        if (sel.has_rot_x && !turned_within(sel.rot_x, ents_.pitch[row])) return false;
        if (sel.has_rot_y && !turned_within(sel.rot_y, ents_.yaw[row])) return false;
        // "entity instanceof ServerPlayer player && level.matches(player.experienceLevel)"
        if (sel.has_level && !(is_player && sel.level.matches(players_[row].xp.level))) return false;
        return around.has(ents_.x[row], ents_.y[row], ents_.z[row], [&] { return box_of(row); });
    };
    if (sel.current_entity) {  // @s
        const u32 row = players ? player_of(source) : entity_of(source);
        if (row == kNone || !matches(row)) return;
        if (UNLIKELY(!sel.scores.empty())) {
            std::vector<u32> only{row};
            Scores::keep_scored(*this, sel, only);
            if (only.empty()) return;
        }
        slots.push_back(ents_.slot[row]);
        return;
    }
    // "if (isWorldLimited()) addEntities(result, sender.getLevel(), ...)": a selector that looks around a place
    // looks in the source's level - which `execute in` may have made another dimension's, where nobody of this
    // game is (that game is asked: Game::asks).
    if (sel.world_limited && source.dimension != dimension_) return;
    std::vector<u32>& rows = select_scratch_;
    rows.clear();
    // getResultLimit: an unordered search stops when it has enough.
    // (Whose scores are asked for is asked of all that are left at once, below: until then nobody knows who is one too many.)
    const u32 limit = !sel.scores.empty()                      ? ~0u
                      : one                                    ? 1u
                      : sel.order == cmd::Selector::kArbitrary ? static_cast<u32>(sel.max_results)
                                                               : ~0u;
    // (`unsorted`: everybody it names, for a list that is shuffled as one with the other dimensions' - Game::choose.)
    if (players && !sel.world_limited && np > 1) {
        // "for (ServerPlayer player : sender.getServer().getPlayerList().getPlayers())": players that are looked for
        // anywhere are found in the order of that list - who joined first, who came back from death as if it had
        // joined then (Player::listed_ns) - which is not the order of a game's rows once somebody has left it or
        // come to it from another dimension. (Those a place limits: the level's own players, in its order.)
        std::vector<u32>& listed = select_order_;
        listed.resize(np);
        for (u32 row = 0; row < np; ++row) listed[row] = row;
        std::sort(listed.begin(), listed.end(), [&](u32 a, u32 b) {
            const u64 la = players_[a].listed_ns, lb = players_[b].listed_ns;
            return la != lb ? la < lb : ents_.slot[a] < ents_.slot[b];
        });
        for (u32 i = 0; i < np && rows.size() < limit; ++i)
            if (matches(listed[i])) rows.push_back(listed[i]);
    } else {
        // "level.getEntities(type, absoluteAabb, predicate, result, limit)": who is looked for in a box is looked for in the
        // sections about it, where who is wider than four blocks may not be, though its own box meets this one. (Of players alone
        // each is asked: getPlayers.)
        const world::Aabb& box = around.box;
        // (Of a small box among many it is asked who is in it: `execute as @a at @s if entity @e[distance=..3]` would look at all
        // there are for each. In the same order, so that the first few are the same few.)
        constexpr u32 kMany = 64;
        const double cells = ((box.max[0] - box.min[0]) / 4 + 3) * ((box.max[2] - box.min[2]) / 4 + 3);
        if (!players && around.boxed && ents_.size() > kMany && cells * 2 < ents_.size()) {
            entities_in(box, select_near_, true);
            std::sort(select_near_.begin(), select_near_.end());
            for (usize i = 0; i < select_near_.size() && rows.size() < limit; ++i)
                if (matches(select_near_[i])) rows.push_back(select_near_[i]);
        } else {
            for (u32 row = 0, n = players ? np : ents_.size(); row < n && rows.size() < limit; ++row)
                if (matches(row) && (players || !around.boxed || in_search(row, box))) rows.push_back(row);
        }
    }
    // (Asked more than a line may: some have not been asked, and nobody is done anything to for being among the first.)
    if (UNLIKELY(conditions && Tables::come_to_an_end(*this))) return;
    if (UNLIKELY(!sel.scores.empty())) Scores::keep_scored(*this, sel, rows);
    // sortAndLimit
    if (unsorted) {
        for (const u32 row : rows) slots.push_back(ents_.slot[row]);
        return;
    }
    if (rows.size() > 1 && sel.order != cmd::Selector::kArbitrary) {
        if (sel.order == cmd::Selector::kRandom) {  // Collections.shuffle
            for (usize i = rows.size(); i > 1; --i) std::swap(rows[i - 1], rows[random_int(static_cast<u32>(i))]);
        } else {
            const auto distance2 = [&](u32 row) {
                const double dx = ents_.x[row] - around.at[0], dy = ents_.y[row] - around.at[1], dz = ents_.z[row] - around.at[2];
                return dx * dx + dy * dy + dz * dz;
            };
            const bool nearest = sel.order == cmd::Selector::kNearest;
            std::stable_sort(rows.begin(), rows.end(),
                             [&](u32 a, u32 b) { return nearest ? distance2(a) < distance2(b) : distance2(a) > distance2(b); });
        }
    }
    if (rows.size() > static_cast<usize>(sel.max_results)) rows.resize(static_cast<usize>(sel.max_results));
    for (const u32 row : rows) slots.push_back(ents_.slot[row]);
}

// ---------------------------------------------------------------------------- what commands do

// Entity.lookAt(anchor, pos) as LookAt.perform calls it for a teleport's `facing`: the entity is
// turned to a place - `at_slot`: to the feet or the eyes of that entity, which is where the place
// is - from its own feet, or its eyes (the source's anchor: `execute anchored eyes`). A player turns itself too
// (ServerPlayer.lookAt), told the place or the entity.
void Game::look_at(u32 row, double x, double y, double z, bool from_eyes, u32 at_slot, bool at_eyes) {
    if (at_slot != kNone) {  // EntityAnchorArgument.Anchor.apply(entity)
        const u32 at = ents_.by_slot(at_slot);
        x = ents_.x[at], y = ents_.y[at], z = ents_.z[at];
        if (at_eyes) y = y + static_cast<double>(size_of(at).eyes);  // Entity.getEyeHeight(), as it is now
    }
    // A player that the same command has just sent to another dimension (teleport_across) stands there, to
    // vanilla, when it is turned: the angles are from where it will stand, and what its client is told of
    // them follows what its arrival sends.
    Departure* leaving = row < players_.size() ? departure_of(row) : nullptr;
    const double xd = x - (leaving ? leaving->arrival.x : ents_.x[row]);
    double from_y = leaving ? leaving->arrival.y : ents_.y[row];
    if (from_eyes) from_y = from_y + static_cast<double>(size_of(row).eyes);
    const double yd = y - from_y;
    const double zd = z - (leaving ? leaving->arrival.z : ents_.z[row]);
    const auto [yaw, pitch] = phys::turned_along(xd, yd, zd);
    if (leaving) {
        leaving->arrival.pitch = pitch, leaving->arrival.yaw = yaw;
        // An entity that is no player has an id of this world's, which in the world it goes to is another
        // entity's or nobody's: its client is told the place alone - what vanilla's client makes of an entity
        // it does not know, which is what one in another dimension is to it. (A player's id is the server's.)
        const u32 at = at_slot == kNone ? kNone : ents_.by_slot(at_slot);
        if (at != kNone && at < players_.size())
            write_packet(leaving->after, players_[row].threshold,
                         cb::PlayerLookAt{from_eyes, x, y, z, true, ents_.net_id(at), at_eyes ? 1u : 0u});
        else
            write_packet(leaving->after, players_[row].threshold, cb::PlayerLookAt{from_eyes, x, y, z});
        return;
    }
    ents_.pitch[row] = pitch;
    ents_.yaw[row] = yaw;
    set_head_yaw(row, ents_.yaw[row]);
    // LivingEntity.lookAt: "yBodyRot = yHeadRot" - its body with its head, which goes back to where the body is turned
    // (LookControl): it is what holds a mob to the place. (What only turns it - a rotation - leaves its body.) Its own look has
    // no say in the tick that comes (LookAt.perform: Mob.disableLookControlThisTick).
    if (ai::Mind* m = mind_of(ents_.slot[row])) m->body_yaw = ents_.head_yaw[row], m->bits |= ai::kLookHeld;
    if (row >= players_.size()) return;
    if (at_slot == kNone)
        send(row, cb::PlayerLookAt{from_eyes, x, y, z});
    else
        send(row, cb::PlayerLookAt{from_eyes, x, y, z, true, ents_.net_id(ents_.by_slot(at_slot)), at_eyes ? 1u : 0u});
}

// Entity.forceSetRotation(yRot, relativeY, xRot, relativeX), as RotateCommand calls it: the angles, or what is added
// to the entity's own (PositionMoveRotation.calculateAbsolute: the pitch within a quarter turn), then setYRot - an
// angle that is no number is no change - setYHeadRot and setXRot (xRot % 360, within a quarter turn again). Whoever
// sees it hears of it with its next update. A player is told the angles as they were given (ServerPlayer: its client
// turns itself, by them or to them: player_rotation).
void Game::force_set_rotation(u32 row, float yaw, bool relative_yaw, float pitch, bool relative_pitch) {
    const float y = (relative_yaw ? ents_.yaw[row] : 0.0f) + yaw;
    const float x = std::clamp((relative_pitch ? ents_.pitch[row] : 0.0f) + pitch, -90.0f, 90.0f);
    // (LivingEntity.setYHeadRot takes what setYRot refused; a head turned to no angle at all is left as it was.)
    if (std::isfinite(y)) {
        ents_.yaw[row] = y;
        set_head_yaw(row, y);
    }
    ents_.pitch[row] = std::clamp(std::fmod(x, 360.0f), -90.0f, 90.0f);
    if (ai::Mind* m = mind_of(ents_.slot[row])) m->bits |= ai::kLookHeld;  // Mob.forceSetRotation: disableLookControlThisTick
    if (row < players_.size()) send(row, cb::PlayerRotation{yaw, relative_yaw, pitch, relative_pitch});
}

// TeleportCommand.performTeleport, within one dimension: teleport, and behind it "if (!(victim instanceof LivingEntity living)
// || !living.isFallFlying()) { victim.setDeltaMovement(victim.getDeltaMovement().multiply(1.0, 0.0, 1.0));
// victim.setOnGround(true); }" - which is the command's alone: whom a chorus fruit, a pearl or a block under its feet moves
// falls on as it fell, and stands if it stood.
bool Game::perform_teleport(u32 row, double x, double y, double z, u32 relatives, float yaw, float pitch) {
    const bool glides = row < players_.size() && players_[row].own.glides;
    if (!teleport(row, x, y, z, relatives, yaw, pitch, true, nullptr, !glides)) return false;
    // "if (victim instanceof PathfinderMob mob) mob.getNavigation().stop()": it goes nowhere from there by a way it had (whatever
    // thinks here is one).
    if (ai::Mind* m = mind_of(ents_.slot[row])) ai::nav_stop(m->nav, path_pool_);
    return true;
}

// Entity.teleportTo(level, x, y, z, relatives, yRot, xRot): `x`, `y`, `z` and the rotation are where the entity is to be;
// `relatives` says which of them its client is to take as an offset from where it is (a player keeps moving
// through a "~ ~10 ~"). False - and nothing done - outside the world's bounds.
// `moves`: a portal's, within one dimension (Entity.teleportSameDimension, and ServerPlayer.teleport's
// "connection.teleport(...)" where the level is the same): how it moves when it is there is given.
// `lands`: the command's (perform_teleport): it falls no more, and stands.
// What is no player and has neither is what a block that grew pushed up (Entity.teleportRelative): put there, and nobody told.
// Whoever sits on something gets off it for this, and whoever sits on what goes goes along - but for `rides_on`: it is where it
// sits, or gets off, or was pushed up with what it sits on, and is no TeleportTransition of its own.
bool Game::teleport(u32 row, double x, double y, double z, u32 relatives, float yaw, float pitch, bool reset_camera,
                    const double* moves, bool lands, bool rides_on) {
    if (!spawnable(x, y, z)) return false;
    if (!rides_on)
        if (const auto fn = hooks_of(ents_.type[row]).teleports; UNLIKELY(fn != nullptr)) fn(*this, row);
    if (UNLIKELY(!locals_.empty())) forget_exit(row);
    // ServerPlayer.teleportTo: "if (isSleeping()) stopSleepInBed(true, true)" - before it is anywhere else.
    if (row < players_.size() && UNLIKELY(sleeping(row))) stop_sleep_in_bed(row, true, true);
    // ServerPlayer.teleportTo(..., resetCamera): who looked through another's eyes looks through its own.
    // (And behind it "connection.resetFlyingTicks()". Vanilla does that for whom it takes to what they look through, too - who
    // does watches, and may fly.)
    if (reset_camera && row < players_.size()) {
        set_camera(row, row);
        players_[row].aloft.ticks = players_[row].aloft.vehicle_ticks = 0;
    }
    // What travels: offsets for the relative parts, the rest as they are.
    Transition t;
    t.x = relatives & kRelX ? x - ents_.x[row] : x;
    t.y = relatives & kRelY ? y - ents_.y[row] : y;
    t.z = relatives & kRelZ ? z - ents_.z[row] : z;
    t.yaw = wrap_degrees(relatives & kRelYRot ? yaw - ents_.yaw[row] : yaw);
    t.pitch = wrap_degrees(relatives & kRelXRot ? pitch - ents_.pitch[row] : pitch);
    t.relatives = relatives;
    if (moves) t.moves = true, std::copy_n(moves, 3, t.v);
    if (LIKELY(!ents_.mounted(row))) {
        move_by(row, t, lands);
    } else if (rides_on) {
        move_by(row, t, lands);
        position_passengers(row);  // Entity.teleportTo(x, y, z): "teleportPassengers()"
    } else {
        // "if (!transition.asPassenger()) stopRiding()" - and ServerPlayer.teleport's "removeVehicle()", which puts it nowhere.
        if (row < players_.size())
            remove_vehicle(row);
        else
            stop_riding(row);
        teleport_riders(row, t);
        move_by(row, t, lands);
    }
    return true;
}

// How `row`, which sits on `vehicle` or on who sits there, goes along where that is sent (Entity.calculatePassengerTransition,
// PositionMoveRotation.of).
Seat Game::carried(u32 row, u32 vehicle) const {
    Seat s;
    s.at[0] = ents_.x[row] - ents_.x[vehicle], s.at[1] = ents_.y[row] - ents_.y[vehicle],
    s.at[2] = ents_.z[row] - ents_.z[vehicle];
    s.turned[0] = ents_.yaw[row] - ents_.yaw[vehicle], s.turned[1] = ents_.pitch[row] - ents_.pitch[vehicle];
    s.yaw = ents_.yaw[row], s.pitch = ents_.pitch[row];
    const double v[3] = {ents_.vx[row], ents_.vy[row], ents_.vz[row]};
    // (A player's own: it has left its seat by the time ServerPlayer.teleport into another level asks getKnownMovement.)
    std::copy_n(row < players_.size() ? players_[row].known : v, 3, s.v);
    return s;
}

// Entity.teleportSameDimension, ahead of its own: "for (Entity passenger : getPassengers()) passenger.teleport(
// calculatePassengerTransition(transition, passenger))" - each as far from it as it is now, and those on them. A player's client
// is told where that is, as of any teleport of it.
void Game::teleport_riders(u32 row, const Transition& t) {
    std::vector<u32> all;
    ents_.riding.indirect(ents_.slot[row], all);
    std::vector<Transition> to;  // (all of them first: each is taken from where they were)
    for (const u32 slot : all) {
        if (const auto fn = hooks_of(ents_.type[ents_.by_slot(slot)]).teleports; UNLIKELY(fn != nullptr))
            fn(*this, ents_.by_slot(slot));
        const Seat seat = carried(ents_.by_slot(slot), row);
        const std::array<double, 3> had = known_movement(ents_.by_slot(slot));  // (it sits there still: whoever steers moves it)
        Transition of = t;
        of.as_passenger = true;
        if (!(t.relatives & kRelX)) of.x = t.x + seat.at[0];
        if (!(t.relatives & kRelY)) of.y = t.y + seat.at[1];
        if (!(t.relatives & kRelZ)) of.z = t.z + seat.at[2];
        if (!(t.relatives & kRelYRot)) of.yaw = t.yaw + seat.turned[0];
        if (!(t.relatives & kRelXRot)) of.pitch = t.pitch + seat.turned[1];
        Coming who;
        who.yaw = seat.yaw, who.pitch = seat.pitch, who.vx = had[0], who.vy = had[1], who.vz = had[2];
        Placed at;
        settle_motion(who, of.yaw, of.pitch, t.relatives, at);
        of.moves = true, of.v[0] = at.vx, of.v[1] = at.vy, of.v[2] = at.vz;
        to.push_back(of);
    }
    for (usize i = 0; i < all.size(); ++i) move_by(ents_.by_slot(all[i]), to[i], false);
}

// Entity.sendTeleportTransitionToPlayers, to those who sit on it: whoever steers it is told what it was sent to, as its own
// client would be, and the others where that is.
void Game::tell_riders(u32 row, const Transition& t) {
    std::vector<u32> all;
    ents_.riding.indirect(ents_.slot[row], all);
    const u32 steers = controlling_passenger(row);
    const bool on_ground = (ents_.flags[row] & entity::flag::kOnGround) != 0;
    for (const u32 slot : all) {
        const u32 pi = ents_.by_slot(slot);
        if (pi >= players_.size()) continue;
        if (pi == steers)
            send(pi, cb::TeleportEntity{ents_.net_id(row), t.x, t.y, t.z, 0, 0, 0, t.yaw, t.pitch, t.relatives, on_ground});
        else
            send(pi, cb::TeleportEntity{ents_.net_id(row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.vx[row], ents_.vy[row],
                                        ents_.vz[row], ents_.yaw[row], ents_.pitch[row], 0, on_ground});
    }
}

// Entity.teleportSetPosition, and ServerGamePacketListenerImpl.teleport of a player: it is there, and whoever is to hear of that
// at once does.
void Game::move_by(u32 row, const Transition& t, bool lands) {
    const u32 relatives = t.relatives;
    // PositionMoveRotation.calculateAbsolute
    const double old_x = ents_.x[row], old_z = ents_.z[row];
    ents_.x[row] = relatives & kRelX ? ents_.x[row] + t.x : t.x;
    ents_.y[row] = relatives & kRelY ? ents_.y[row] + t.y : t.y;
    ents_.z[row] = relatives & kRelZ ? ents_.z[row] + t.z : t.z;
    // Shulker.setPos: the middle of a block's floor - and one that has had a tick and is in another block for it is
    // shut, as far as anybody sees. But teleportSetPosition has put it where it goes before it asks that (setPosRaw, then
    // reapplyPosition): it stays as open as it was wherever it is sent, unless the floor it is nearest to is the next one up.
    if (UNLIKELY(row >= players_.size() && ents_.type[row] == entity_type::kShulker)) {
        const i32 sent_to = floor_int(ents_.y[row]);
        shulker_middle(ents_.x[row], ents_.y[row], ents_.z[row]);
        if (floor_int(ents_.y[row]) != sent_to && tick_count(row) != 0)
            ents_.set_state(row, 0, proto::gen::entity_data::shulker::kPeek);
    }
    // BlockAttachedEntity.setPos: what hangs is in the block it is sent to, wherever in it that is.
    if (UNLIKELY(row >= players_.size() && hangs(row))) hung_goes(ents_.slot[row], ents_.x[row], ents_.y[row], ents_.z[row]);
    if (UNLIKELY(row >= players_.size() && ents_.type[row] == entity_type::kLeashKnot)) {  // (...and a knot in the middle of it)
        double at[3];
        leash::knot_place({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])}, at);
        ents_.x[row] = at[0], ents_.y[row] = at[1], ents_.z[row] = at[2];
    }
    if (UNLIKELY(entity::is_cart(ents_.type[row]))) carts_.find(ents_.slot[row])->was_somewhere = false;  // reapplyPosition
    ents_.yaw[row] = (relatives & kRelYRot ? ents_.yaw[row] : 0.0f) + t.yaw;
    ents_.pitch[row] = std::clamp((relatives & kRelXRot ? ents_.pitch[row] : 0.0f) + t.pitch, -90.0f, 90.0f);
    // (teleportSetPosition: "setYHeadRot(absoluteDestination.yRot())". Whom a block pushes up is put there by snapTo, which
    // leaves its head as it was - but for a player: ServerPlayer.teleportRelative goes through connection.teleport.)
    if (LIKELY(row < players_.size() || lands || t.moves)) set_head_yaw(row, ents_.yaw[row]);
    // The velocity stays along the axes that moved relatively (calculateDelta: the transition's own is zero) - which of a
    // player is what its client's last move was (PositionMoveRotation.of: getKnownMovement).
    const std::array<double, 3> had = known_movement(row);
    ents_.vx[row] = relatives & kRelDeltaX ? had[0] + 0.0 : 0.0;
    ents_.vy[row] = relatives & kRelDeltaY ? had[1] + 0.0 : 0.0;
    ents_.vz[row] = relatives & kRelDeltaZ ? had[2] + 0.0 : 0.0;
    if (t.moves) ents_.vx[row] = t.v[0], ents_.vy[row] = t.v[1], ents_.vz[row] = t.v[2];
    // Entity.sendTeleportTransitionToPlayers: whoever sees an entity that clients move by
    // themselves (an item, a primed TNT), or one that is never updated otherwise, is told at
    // once - with what it is at this point; the others hear of it at its next update.
    if (row >= players_.size() && (lands || t.moves) && !t.as_passenger) {
        const bool ridden = is_vehicle(row);
        if (UNLIKELY(ridden)) tell_riders(row, t);
        const u32 type = ents_.type[row];
        if (entity_type::kInfo[type].update_interval == 0 || proto::gen::physics::kEntity[type].simulated) {
            scratch_.clear();
            write_packet(scratch_, s_.compression_threshold,
                         cb::TeleportEntity{ents_.net_id(row), ents_.x[row], ents_.y[row], ents_.z[row], ents_.vx[row],
                                            ents_.vy[row], ents_.vz[row], ents_.yaw[row], ents_.pitch[row], 0,
                                            (ents_.flags[row] & entity::flag::kOnGround) != 0});
            if (LIKELY(!ridden)) {
                tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
            } else {  // (but those on it, who have been told)
                for (u32 pi = 0; pi < players_.size(); ++pi)
                    if (tracker_.sees(pi, row) && !same_vehicle(pi, row)) out(pi).append(scratch_.data, scratch_.len);
            }
        }
    }
    // ...then TeleportCommand.performTeleport takes the fall out of it and puts it on the ground.
    if (lands) {
        ents_.vy[row] = 0;
        ents_.flags[row] |= entity::flag::kOnGround;
    }
    ents_.flags[row] |= entity::flag::kMoved;

    if (row < players_.size()) {  // ServerGamePacketListenerImpl.teleport
        put_down(row, ents_.vx[row], ents_.vy[row], ents_.vz[row]);
        reset_position(row);
        Player& p = players_[row];
        await_answer(row);
        send(row, cb::PlayerPosition{p.teleport_id, t.x, t.y, t.z, 0, 0, 0, t.yaw, t.pitch, relatives});
        view_follows(row);  // ChunkMap.move
    } else if (const u32 slot = ents_.slot[row]; slot < item_of_slot_.size() && item_of_slot_[slot] != kNone) {
        move_item_cell(slot, old_x, old_z);  // an item lies in the grid cell of where it is
    } else if (slot < orbs_.size() && orbs_[slot].alive) {
        move_orb_cell(slot, old_x, old_z);  // ...and so does an orb
    } else if (is_shot(slot)) {
        move_in_target_grid(slot, ents_.x[row], ents_.z[row]);  // ...and what flies
        if (UNLIKELY(shot_cells_kept_)) move_in_shot_cells(slot);
    }
    // Where it stands now: the grid of what can be pushed, and - for what moves by itself -
    // TeleportCommand.performTeleport's setOnGround(true), which looks for the block under it.
    const u32 slot = ents_.slot[row];
    wake(slot);
    const PoseSize size = size_of(row);
    wake_touching(box_of(row, size), slot);
    if (slot < movers_.size()) {
        Mover& mv = movers_[slot];
        if (mv.in_grid) move_in_push_grid(slot, ents_.x[row], ents_.z[row]);
        if (mv.in_still_grid) move_in_still_grid(slot, ents_.x[row], ents_.z[row]);
        if (UNLIKELY(mv.wall != kNone)) wake_at_wall(row);
        if (mv.kind != proto::gen::physics::kMoverNone ||
            row < players_.size()) {  // (a player's body is its connection's to tick)
            phys::World w = phys_world();
            if (lands) phys::set_on_ground(w, size.width, size.height, motion_of(row), mv.body, true);
            if (lands && row < players_.size()) players_[row].own.on_ground = true;
        }
    }
}

// ServerPlayer.teleportTo(level, ...) as TeleportCommand.performTeleport calls it, into another dimension: what
// of ServerPlayer.teleport is the side of the level it leaves. The player is marked, and goes when this loop
// ends (server/travel.cpp); where it will be, how it will be turned and how it will move there is worked out
// here, where its angles and its speed are (PositionMoveRotation.calculateAbsolute) - `relatives` holds no
// part of the place (TeleportCommand.getRelatives: of another dimension, none). False: it does not go - its
// death is over (who is out of the level is no entity of it: ServerPlayer.teleport, "if (isRemoved()) return
// null"), or it is on its way already. Who is dying still - its twenty ticks are not over - goes as anybody
// does, and dies on where it arrives (LivingEntity.tickDeath is the entity's, whatever level it is in).
bool Game::teleport_across(u32 pi, u32 dimension, double x, double y, double z, u32 relatives, float yaw, float pitch) {
    if ((ents_.flags[pi] & entity::flag::kGone) || (dirty_[pi] & kLeaving)) return false;
    Arrival a = exact_arrival(pi, x, y, z, relatives, yaw, pitch);
    if (!players_[pi].own.glides) a.vy = 0.0, a.on_ground = true;  // (performTeleport's part, as in perform_teleport)
    if (!mark_leaving(pi, dimension, a)) return false;
    // ServerPlayer.teleportTo: who slept is up, and who looked through another's eyes looks through its own -
    // before it is anywhere else.
    if (UNLIKELY(sleeping(pi))) stop_sleep_in_bed(pi, true, true);
    set_camera(pi, pi);
    players_[pi].aloft.ticks = players_[pi].aloft.vehicle_ticks = 0;  // "connection.resetFlyingTicks()"
    return true;
}

// A place and a facing in another dimension, as an arrival: the server's side of
// ServerGamePacketListenerImpl.teleport (PositionMoveRotation.calculateAbsolute), worked out where it leaves.
Arrival Game::exact_arrival(u32 pi, double x, double y, double z, u32 relatives, float yaw, float pitch) const {
    Arrival a;
    a.kind = Arrival::kExact;
    a.x = x, a.y = y, a.z = z;
    a.relatives = relatives;
    a.told_yaw = wrap_degrees(relatives & kRelYRot ? yaw - ents_.yaw[pi] : yaw);
    a.told_pitch = wrap_degrees(relatives & kRelXRot ? pitch - ents_.pitch[pi] : pitch);
    a.yaw = (relatives & kRelYRot ? ents_.yaw[pi] : 0.0f) + a.told_yaw;
    a.pitch = std::clamp((relatives & kRelXRot ? ents_.pitch[pi] : 0.0f) + a.told_pitch, -90.0f, 90.0f);
    a.vx = relatives & kRelDeltaX ? players_[pi].known[0] : 0.0;  // (PositionMoveRotation.of: getKnownMovement)
    a.vy = relatives & kRelDeltaY ? players_[pi].known[1] : 0.0;
    a.vz = relatives & kRelDeltaZ ? players_[pi].known[2] : 0.0;
    a.on_ground = (ents_.flags[pi] & entity::flag::kOnGround) != 0;  // (of which no teleport says anything)
    return a;
}

// EntityType.create + Level.addFreshEntity, for what /summon makes: the entity's slot. A
// primed TNT ticks as any other; a mob whose classes are ported has its mind from here on, any other falls,
// slides and is pushed as one that wants nothing does. What nothing here moves stays
// where it is put, and if a client would let it fall by itself, it is told that it does not.
// `yaw`: where it looks - a living thing's head too (/summon: 0; a spawn egg draws one).
u32 Game::summon(u32 type, double x, double y, double z, float yaw) {
    namespace gp = proto::gen::physics;
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    // FallingBlockEntity.DEFAULT_BLOCK_STATE: without a tag to say otherwise it is sand.
    if (type == entity_type::kFallingBlock)
        return add_falling(uuid, static_cast<BlockState>(gen::block::kSand), x, y, z, 0, false);
    // An ExperienceOrb as EntityType.create makes it: worth nothing (DEFAULT_VALUE), with no hop.
    if (type == entity_type::kExperienceOrb) return add_orb(uuid, yaw, x, y, z, 0, 0, 0, 0, 1, 0, 5);
    // What flies, as EntityType.create makes it: still, nobody's, and the item its class is of.
    if (const u8 kind = shot_kind(type); kind != kNoShot) {
        const double still[3] = {0, 0, 0};
        return add_shot(type, uuid, x, y, z, still, yaw, 0, default_shot_item(kind), kNone);
    }
    // A cloud as its class makes one - and as a tag without its entries has it (AreaEffectCloud.readAdditionalSaveData).
    if (type == entity_type::kAreaEffectCloud) {
        const u32 slot = add_cloud(uuid, x, y, z, yaw, 0);
        load_cloud(slot, {});
        return slot;
    }
    if (type == entity_type::kOminousItemSpawner)
        return add_item_spawner(uuid, x, y, z, yaw, 0);                               // (of nothing, and gone at once)
    if (type == entity_type::kLightningBolt) return add_bolt(uuid, x, y, z, yaw, 0);  // server/lightning.cpp
    if (UNLIKELY(type == entity_type::kLeashKnot))  // (BlockAttachedEntity.setPos: in the block it is put in)
        return ents_.slot[make_knot({floor_int(x), floor_int(y), floor_int(z)})];
    if (UNLIKELY(type == entity_type::kShulker)) shulker_middle(x, y, z);
    // (Entity.load of a tag without a `Facing`: a frame faces down, a painting south.)
    if (UNLIKELY(type == entity_type::kCushion)) {
        const double at[3] = {x, y, z};
        return make_cushion(at);
    }
    if (UNLIKELY(entity::hangs(type)))
        return make_hung(type, {floor_int(x), floor_int(y), floor_int(z)}, entity::is_frame(type) ? u32{world::kDown} : 3u);
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(type, false, uuid, x, y, z, yaw, 0, moved);
    const u32 slot = ents_.slot[row];
    const u8 mover = gp::kEntity[type].mover;
    if (type == entity_type::kTnt) {
        ents_.fuse[row] = 80;  // PrimedTnt.DEFAULT_FUSE_TIME: the value clients assume
        tnt_.push_back(slot);
        start_ticking(slot, gp::kMoverTnt);
    } else if (mover == gp::kMoverLiving || mover == gp::kMoverArmorStand || mover == gp::kMoverDragon) {
        start_ticking(slot, mover);
        enter_push_grid(slot, x, z, entity_type::kInfo[type].width);
        wake_touching(world::entity_box(x, y, z, entity_type::kInfo[type].width, entity_type::kInfo[type].height), slot);
    } else if (type == entity_type::kItem) {
        start_ticking(slot, kMoverEmptyItem);  // an item of nothing: gone with its first tick
    } else if (type == entity_type::kEndCrystal) {
        crystal_made(slot);  // server/end/crystals.cpp
    } else if (type == entity_type::kEvokerFangs) {
        fangs_made(slot);  // server/mobs/evoker_fangs.cpp
    } else if (entity::is_hull(type)) {
        vehicle_made(slot);  // server/entities/vehicles.cpp
    } else if (!entity_type::kInfo[type].living) {
        ents_.set_no_gravity(row, true);
        enter_still_grid(slot, x, z, entity_type::kInfo[type].width);
    } else {
        keep_untickable(slot);
        enter_still_grid(slot, x, z, entity_type::kInfo[type].width);
        attr_pending_.push_back(ents_.handle(row));  // it lives, and nothing here ticks it: refresh_pending_attributes
    }
    if (const entity::Variants kinds = entity::variants_of(type); UNLIKELY(kinds.made_as() | kinds.sounds_as()))
        ents_.make_cold(row).variant = kinds.made_as(), ents_.make_cold(row).sound = kinds.sounds_as();
    if (UNLIKELY(entity::is_horse(type))) horse_made(slot);               // server/mobs/mob_horse.cpp
    if (UNLIKELY(type == entity_type::kZombieVillager)) draw_trade(row);  // (ZombieVillager.defineSynchedData)
    if (UNLIKELY(type == entity_type::kPufferfish))
        ents_.make_cold(row);  // (as it is made it is half its type's size: has_own_size)
    return slot;
}

// Entity.discard, whatever the entity is.
void Game::remove_entity(u32 slot, bool leaves, bool killed) {
    if (UNLIKELY(enchants_ != nullptr)) Enchants::entity_gone(*this, ents_.by_slot(slot));
    if (const auto fn = hooks_of(ents_.type[ents_.by_slot(slot)]).removed; UNLIKELY(fn != nullptr)) fn(*this, slot, leaves);
    // LivingEntity.remove, behind what its class does ahead of "super.remove(reason)": "if (reason == KILLED || reason ==
    // DISCARDED) triggerOnDeathMobEffects(level, reason)" - of one that is discarded no effect does anything -, and what these do
    // may make entities.
    if (UNLIKELY(killed)) effects_of_the_dead(ents_.by_slot(slot), true);
    if (UNLIKELY(!raids_.empty())) raider_gone(ents_.by_slot(slot));  // (what its raid counts it as until it next looks)
    unride(ents_.by_slot(slot), leaves);                              // setRemoved: it gets off, and whoever sits on it does
    if (UNLIKELY(holds_.find(slot) != nullptr)) {
        // AbstractChestBoat, AbstractMinecartContainer.remove, chestVehicleRemoved: "if (reason.shouldDestroy() &&
        // getGameRules().get(ENTITY_DROPS)) Containers.dropContents(serverLevel, entity, this)", ahead of anything else of it.
        // (What a horse carries falls when it dies.)
        if (!leaves && entity_drops_ && entity::is_hull(ents_.type[ents_.by_slot(slot)])) drop_hold(slot);
        hold_gone(slot);
    }
    // AbstractBoat.remove, behind that: "if (reason.shouldDestroy() && isLeashed()) dropLeash()". (A mob has no such thing: its
    // lead is gone with it, but where it dies - which is not at once.)
    if (UNLIKELY(!ents_.leads.none()) && !leaves && entity::is_boat(ents_.type[ents_.by_slot(slot)])) let_go(slot, true);
    // "levelCallback.onRemove(reason)": EntityCallbacks.onDestroyed - behind what the class does of it, so the parts of a cube
    // are of its team before it is none's. (One that leaves with its chunk, or for another dimension, is of its team still.)
    if (!leaves)
        Scores::gone(*this, ents_.by_slot(slot));
    else
        remember(ents_.by_slot(slot));
    if (slot < item_of_slot_.size() && item_of_slot_[slot] != kNone) return remove_item(slot, true);
    if (slot < orbs_.size() && orbs_[slot].alive) return remove_orb(slot, true);
    if (is_shot(slot)) return remove_shot(slot, true);
    if (is_cloud(slot)) return remove_cloud(slot, true);
    if (is_item_spawner(slot)) return remove_item_spawner(slot, true);
    if (UNLIKELY(!bolts_.empty())) bolt_gone(slot);
    if (UNLIKELY(!fangs_.none())) fangs_.drop(slot);
    std::erase(tnt_, slot);
    if (UNLIKELY(!tnt_lit_.none())) tnt_lit_.drop(slot);
    if (slot < falling_.size() && falling_[slot].alive) {
        falling_[slot] = {};
        std::erase(falling_slots_, slot);
    }
    if (const u32 type = ents_.type[ents_.by_slot(slot)]; UNLIKELY(entity::is_hull(type)))
        vehicle_gone(slot);
    else if (UNLIKELY(entity::is_horse(type)))
        horse_gone(slot), mount_gone(slot);
    else if (UNLIKELY(type == entity_type::kPig || type == entity_type::kStrider))
        mount_gone(slot);
    if (UNLIKELY(merchants_.find(slot) != nullptr)) merchant_gone(slot);
    if (UNLIKELY(!fights_.none())) fights_.drop(slot);
    Locator::gone(*this, slot);  // LivingEntity.onRemoval
    stop_ticking(slot);
    leave_push_grid(slot);
    leave_still_grid(slot);
    unhang(slot);
    entity::Store::Moves moved;
    tracker_.despawn(ents_.by_slot(slot), out_.data(), moved);
}

// Level.destroyBlock(pos, true): the block breaks as if mined with an empty hand - it drops
// what its loot table gives, a container spills - and leaves air. False for air.
bool Game::destroy_block_with_drops(BlockPos pos) { return break_block(pos, true); }

// BlockInput.place: the state takes the shape its neighbours give it (unless the change says
// the shape is known), keeps the properties that were spelled out, and is set.
bool Game::place_block_input(BlockPos pos, const cmd::BlockArg& block, u32 flags) {
    BlockState state = flags & kUpdateKnownShape ? block.state : update_from_neighbour_shapes(block.state, pos);
    if (world::is_air(state)) state = block.state;
    // overwriteWithDefinedProperties: "if (state.hasProperty(property)) state = state.setValue(property, value)" -
    // of the state its neighbours made of it, which may be another block's (the upper half of a
    // door is what the lower half is): the property of that name, where that block has it.
    const u32 now_block = world::block_of(state);
    const u32 first = world::block_info(now_block).first_state;
    for (const auto& [index, value] : block.given) {
        world::BlockProperty p = world::block_property(block.block, index);
        if (now_block != block.block) {
            const world::BlockProperty asked = p;
            p = {};
            for (u32 i = 0; i < world::block_property_count(now_block); ++i) {
                const world::BlockProperty q = world::block_property(now_block, i);
                // (A property is one object in vanilla: the same name with the same values.)
                if (q.name == asked.name && q.values.size() == asked.values.size() &&
                    std::equal(q.values.begin(), q.values.end(), asked.values.begin()))
                    p = q;
            }
            if (p.values.empty()) continue;
        }
        const u32 now = (state - first) / p.stride % static_cast<u32>(p.values.size());
        state = static_cast<BlockState>(state + (static_cast<i32>(value) - static_cast<i32>(now)) * static_cast<i32>(p.stride));
    }
    bool affected = set_block(pos, state, flags);
    if (!block.nbt.empty()) {  // ...and the block entity that is there now is loaded from the tag
        block_entity_at(pos);  // (a block that stays what it was may have had none)
        nbt::Doc doc;
        std::string why;
        bool changed = false;
        if (doc.parse(block.nbt, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            load_block_entity(pos, doc.root(), true, changed, why);
        if (changed) world_.block_changed(pos.x, pos.y, pos.z);  // ChunkHolder.blockChanged
        affected |= changed;
    }
    return affected;
}

BlockPos Game::block_pos_of(const cmd::Source& source, const cmd::Coordinates& c) {  // Coordinates.getBlockPos
    double at[3];
    Run::position(*this, source, c, at);
    return {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
}

// ---------------------------------------------------------------------------- the commands

struct Game::Commands {
    // ---- what an argument stands for, now (the getters of vanilla's argument types). Each
    // answers false after telling the source why.

    // Whom a selector names. A line that is run for more than this game brings the answer with it
    // (Invocation::lists: every game's, sorted and cut as one - Game::choose), and the command is run on those
    // of them that are here; else this game is asked, and nobody else has any.
    //
    // Those of a list that are here, as slots (one that has gone since it was found is passed over).
    static void here(Invocation& in, const cmd::NamedList& list, std::vector<u32>& slots) {
        Game& g = in.game;
        slots.clear();
        for (const cmd::Named& n : list.all) {
            if (n.game != g.dimension_) continue;
            const u32 row = g.ents_.by_slot(n.slot);
            if (row != kNone && g.ents_.uuid[row] == n.uuid) slots.push_back(n.slot);
        }
    }
    // (Made once: a line of a pack that finds nobody says it a thousand times, to nobody.)
    static inline const Text kNoEntity = Text::translatable("argument.entity.notfound.entity"),
                             kNoPlayer = Text::translatable("argument.entity.notfound.player");
    // EntitySelector.checkPermissions happens at parse time here (Registry::parse_argument).
    static bool entities(Invocation& in, std::string_view name, std::vector<u32>& slots) {  // EntityArgument.getEntities
        const cmd::Selector& sel = in.value(name)->selector;
        if (const cmd::NamedList* list = in.named_for(sel))
            here(in, *list, slots);
        else
            in.game.select(sel, in.source, false, slots);
        if (slots.empty()) in.fail(kNoEntity);
        return !slots.empty();
    }
    static bool players(Invocation& in, std::string_view name, std::vector<u32>& slots) {  // EntityArgument.getPlayers
        const cmd::Selector& sel = in.value(name)->selector;
        if (const cmd::NamedList* list = in.named_for(sel))
            here(in, *list, slots);
        else
            in.game.select(sel, in.source, true, slots);
        if (slots.empty()) in.fail(kNoPlayer);
        return !slots.empty();
    }
    static bool entity(Invocation& in, std::string_view name, u32& slot) {  // EntitySelector.findSingleEntity
        const cmd::Selector& sel = in.value(name)->selector;
        std::vector<u32> slots;
        if (const cmd::NamedList* list = in.named_for(sel)) {
            if (list->all.size() > 1) return in.fail(tr("argument.entity.toomany"));
            here(in, *list, slots);
        } else {
            in.game.select(sel, in.source, false, slots);
        }
        if (slots.empty()) return in.fail(tr("argument.entity.notfound.entity"));
        if (slots.size() > 1) return in.fail(tr("argument.entity.toomany"));
        slot = slots[0];
        return true;
    }
    // ...one whom the command is not about: it reads where it stands, how it is turned, what it is called - and
    // that one may be in another dimension (a teleport's destination, what somebody is turned to face).
    static bool entity_read(Invocation& in, std::string_view name, cmd::Named& out) {
        const cmd::Selector& sel = in.value(name)->selector;
        if (const cmd::NamedList* list = in.named_for(sel)) {
            if (list->all.empty()) return in.fail(tr("argument.entity.notfound.entity"));
            if (list->all.size() > 1) return in.fail(tr("argument.entity.toomany"));
            out = list->all[0];
            return true;
        }
        std::vector<u32> slots;
        in.game.select(sel, in.source, false, slots);
        if (UNLIKELY(slots.empty())) {
            const Gone* const gone = in.game.gone_self(sel, in.source);
            if (!gone) return in.fail(tr("argument.entity.notfound.entity"));
            out = in.game.named(*gone);
            return true;
        }
        if (slots.size() > 1) return in.fail(tr("argument.entity.toomany"));
        out = in.game.named(in.game.ents_.by_slot(slots[0]));
        return true;
    }
    // Its slot, if it is here still; kNone: it is in another dimension, or gone.
    static u32 slot_here(const Invocation& in, const cmd::Named& n) {
        const Game& g = in.game;
        if (n.game != g.dimension_) return kNone;
        const u32 row = g.ents_.by_slot(n.slot);
        return row != kNone && g.ents_.uuid[row] == n.uuid ? n.slot : kNone;
    }
    // CommandSourceStack.getEntityOrException / getPlayerOrException: who runs the command, where it is about them. One who is in
    // another dimension than the command's level (`execute in the_nether run kill`): nothing is said, and the command is run
    // where they are (Invocation::away) - so a handler asks this before it does or says anything.
    static bool self(Invocation& in, u32& slot, bool must_be_player = false) {
        const Game& g = in.game;
        if (in.source.entity == 0 || (must_be_player && !in.source.is_player))
            return in.fail(tr(must_be_player ? "permissions.requires.player" : "permissions.requires.entity"));
        if (g.elsewhere(in.source)) {
            in.away = true;
            return false;
        }
        const u32 row = must_be_player ? g.player_of(in.source) : g.entity_of(in.source);
        // (It has gone since the line began: vanilla has it in its hand still, and does to it what nobody sees.)
        if (row == kNone) return in.fail(tr(must_be_player ? "permissions.requires.player" : "permissions.requires.entity"));
        slot = g.ents_.slot[row];
        return true;
    }
    static void position(const Invocation& in, const cmd::Coordinates& c, double (&out)[3]) {
        Run::position(in.game, in.source, c, out);
    }
    // BlockPosArgument.getLoadedBlockPos
    static bool loaded_block_pos(Invocation& in, std::string_view name, BlockPos& out) {
        double at[3];
        position(in, in.value(name)->coords, at);
        out = {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
        if (const char* const why = Land::not_loaded(in.game, out)) return in.fail(tr(why));
        in.game.world_.ticking(out.x >> 4, out.z >> 4);  // loaded, and now lit and open to changes
        in.game.read_brought();
        return true;
    }
    // BlockPosArgument.getSpawnablePos: any block a world may hold, loaded or not.
    static bool spawnable_pos(Invocation& in, std::string_view name, BlockPos& out) {
        double at[3];
        position(in, in.value(name)->coords, at);
        out = {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
        if (!spawnable(out.x, out.y, out.z)) return in.fail(tr("argument.pos.outofbounds"));
        return true;
    }
    // RotationArgument's Coordinates.getRotation - "~" against the source's own - as RespawnData.of
    // keeps it: the yaw wrapped, the pitch within [-90, 90]. Without the argument, none at all
    // (WorldCoordinates.ZERO_ROTATION: absolute zeros).
    static void spawn_rotation(const Invocation& in, std::string_view name, float& yaw, float& pitch) {
        yaw = 0.0f, pitch = 0.0f;
        if (const cmd::Value* rotation = in.value(name)) {
            const cmd::Coordinate& y = rotation->coords.c[0];
            const cmd::Coordinate& x = rotation->coords.c[1];
            yaw = static_cast<float>(y.relative ? y.value + static_cast<double>(in.source.yaw) : y.value);
            pitch = static_cast<float>(x.relative ? x.value + static_cast<double>(in.source.pitch) : x.value);
        }
        yaw = wrap_degrees(yaw);
        pitch = std::clamp(pitch, -90.0f, 90.0f);
    }
    // What the world may hold (rule 9): the states of a block whose behaviour is implemented.
    static bool settable(Invocation& in, const cmd::BlockArg& block) {
        const world::BlockInfo& info = world::block_info(block.block);
        const bool known = world::is_air(block.state) ||
                           (info.flags & world::block_flag::kPlaceMask) != world::block_flag::kPlaceNone ||
                           (info.flags & world::block_flag::kSettable);
        if (known) {
            // The tag behind it: whatever of it this server cannot do is said before a block is touched.
            nbt::Doc doc;
            std::string what;
            if (block.nbt.empty() || doc.parse(block.nbt, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
                can_load_block_entity(block.block, doc.root(), what))
                return true;
            return in.fail(Text::literal(what + " are not supported by this server yet"));
        }
        std::string why = "The block ";
        why += world::block_name(block.block);
        why += " is not supported by this server yet";
        return in.fail(Text::literal(why));
    }
    // CommandResponseTracker.sendFeedback for the usual pair of messages: one about the single
    // element, one about how many there were.
    // One sentence of all that was done: of one by its name, of more by their number - `multiple(n)` makes that
    // one. Where the line is run by several games, it is said when all have counted (Game::say_parts):
    // a handler says what it counted through here and in no other way. `failed`: what is said when nobody was
    // counted, where that is the command's failure. `amount`: a number summed beside the count (the tracker's
    // totalValue where it is not the count: the items /clear took) - `multiple(n, sum)` is handed it.
    template <class F>
    static Text plural(F& multiple, u32 n, i32 sum) {
        if constexpr (std::is_invocable_v<F&, u32, i32>)
            return multiple(n, sum);
        else
            return multiple(n);
    }
    // `none`: what is said in the place of `failed` where that sum is nought as well. `broadcast`: Invocation::success's.
    template <class F>
    static i32 feedback(Invocation& in, u32 count, Text single, F&& multiple, const Text* failed = nullptr, i32 amount = 0,
                        const Text* none = nullptr, bool broadcast = true) {
        if (UNLIKELY(in.part != nullptr)) {
            cmd::Part& part = *in.part;
            part.counted = true, part.broadcast = broadcast;
            part.count = count;
            part.amount = amount;
            part.single = std::move(single);
            part.multiple = plural(multiple, static_cast<u32>(Text::kHole), Text::kSumHole);
            if (failed) part.has_failed = true, part.failed = *failed;
            if (none) part.has_none = true, part.none = *none;
            return static_cast<i32>(count);
        }
        if (!in.heard(broadcast)) {
            in.failed = count == 0 && (failed || (none && amount == 0));
            return static_cast<i32>(count);
        }
        if (count == 0 && amount == 0 && none) return in.fail(*none);
        if (count == 0 && failed) return in.fail(*failed);
        in.success(count == 1 ? single : plural(multiple, count, amount), broadcast);
        return static_cast<i32>(count);
    }
    // How many a command was given - what it says when it did nothing to any of them - and the first of them by
    // name: of all of them, in every dimension, where the line was run by more than this game (a name from the
    // game that has it: Named::shown); else of `slots`, which are here.
    static u32 given(const Invocation& in, std::string_view name, const std::vector<u32>& slots, Text* first) {
        const cmd::Value* v = in.has(name) ? in.value(name) : nullptr;
        if (const cmd::NamedList* list = v ? in.named_for(v->selector) : nullptr) {
            if (first && !list->all.empty()) *first = Text::encoded(list->all[0].shown);
            return static_cast<u32>(list->all.size());
        }
        if (first && !slots.empty()) *first = in.game.display_name(in.game.ents_.by_slot(slots[0]));
        return static_cast<u32>(slots.size());
    }

    // EntitySelector.findSinglePlayer: one player, or none found.
    static bool one_player(Invocation& in, std::string_view name, u32& slot) {
        const cmd::Selector& sel = in.value(name)->selector;
        std::vector<u32> slots;
        if (const cmd::NamedList* list = in.named_for(sel)) {
            if (list->all.size() == 1) here(in, *list, slots);
        } else {
            in.game.select(sel, in.source, true, slots);
        }
        if (slots.size() != 1) return in.fail(tr("argument.entity.notfound.player"));
        slot = slots[0];
        return true;
    }

    // ---- /version
    // VersionCommand: what version.json says of this server's version, one line each after a header - told whatever the
    // game rules say (sendSystemMessage), to the source alone.
    static i32 version(Invocation& in) {
        namespace pg = proto::gen;
        Game& g = in.game;
        const auto say = [&](const Text& line) { g.command_message(in.source, line); };
        char hex[16];
        std::snprintf(hex, sizeof hex, "0x%x", static_cast<unsigned>(pg::kProtocolVersion));  // "0x" + Integer.toHexString
        say(tr("commands.version.header"));
        say(tr("commands.version.id").arg(pg::kVersionName));
        say(tr("commands.version.name").arg(pg::kVersionDisplayName));
        say(tr("commands.version.data").arg(pg::kWorldVersion));
        say(tr("commands.version.series").arg(pg::kVersionSeries));
        say(tr("commands.version.protocol").arg(pg::kProtocolVersion).arg(hex));
        say(tr("commands.version.build_time").arg(Text::literal(java_date(pg::kBuildTime))));  // Component.translationArg(Date)
        say(tr("commands.version.pack.resource").arg(pg::kResourcePackVersion));
        say(tr("commands.version.pack.data").arg(pg::kDataPackVersion));
        say(tr(pg::kVersionStable ? "commands.version.stable.yes" : "commands.version.stable.no"));
        return 1;
    }

    // ---- /swing [<targets> [mainhand|offhand [<animation> [<duration>]]]]
    // SwingCommand: of the targets - the source itself without them - what lives swings that arm (LivingEntity.swing:
    // seen by whoever sees it, and by a player itself). One whose arm is in the first half of a swing does not begin
    // again, and is counted all the same. The animation is SwingAnimation.DEFAULT's but for what is named of it.
    static i32 swing(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!entities(in, "targets", slots)) return 0;
        } else {
            u32 slot;
            if (!self(in, slot)) return 0;
            slots.push_back(slot);
        }
        const u32 hand = in.has("offhand") ? cb::SwingAnimation::kOffHand : cb::SwingAnimation::kMainHand;
        proto::Swing how;
        if (const cmd::Value* animation = in.value("animation")) how.type = static_cast<u8>(animation->integer);
        if (const cmd::Value* duration = in.value("duration")) how.ticks = static_cast<u32>(duration->integer);
        u32 count = 0;
        Text first;
        for (const u32 slot : slots) {
            const u32 row = g.ents_.by_slot(slot);
            if (!(g.ents_.flags[row] & entity::flag::kLiving)) continue;
            g.swing(row, hand, how, true);
            if (count++ == 0) first = g.display_name(row);
        }
        const Text failed = tr("commands.swing.failed.notliving");
        return feedback(
            in, count, tr("commands.swing.success.single").arg(std::move(first)),
            [](u32 all) { return tr("commands.swing.success.multiple").arg(all); }, &failed);
    }

    // ---- /ride <target> mount <vehicle> | /ride <target> dismount
    // RideCommand: onto it whether it wants to or not, and whether there is room or not ("target.startRiding(vehicle, true,
    // true)"). The vehicle is read: it may be in another dimension, and then it is refused as such.
    static i32 ride_mount(Invocation& in) {
        Game& g = in.game;
        u32 target = kNone;
        cmd::Named vehicle;
        if (!entity(in, "target", target) || !entity_read(in, "vehicle", vehicle)) return 0;
        const u32 row = g.ents_.by_slot(target), on = slot_here(in, vehicle);
        const Text who = g.display_name(row), what = Text::encoded(vehicle.shown);
        if (const u32 now = g.vehicle_of(row); now != kNone)
            return in.fail(tr("commands.ride.already_riding").arg(who).arg(g.display_name(now)));
        if (vehicle.type == entity_type::kPlayer) return in.fail(tr("commands.ride.mount.failure.cant_ride_players"));
        if (on == target || (on != kNone && g.ents_.riding.carries(target, on)))
            return in.fail(tr("commands.ride.mount.failure.loop"));
        if (on == kNone) return in.fail(tr("commands.ride.mount.failure.wrong_dimension"));
        if (!g.start_riding(row, g.ents_.by_slot(on), true))
            return in.fail(tr("commands.ride.mount.failure.generic").arg(who).arg(what));
        in.success(tr("commands.ride.mount.success").arg(who).arg(what));
        return 1;
    }
    static i32 ride_dismount(Invocation& in) {
        Game& g = in.game;
        u32 target = kNone;
        if (!entity(in, "target", target)) return 0;
        const u32 row = g.ents_.by_slot(target), vehicle = g.vehicle_of(row);
        const Text who = g.display_name(row);
        if (vehicle == kNone) return in.fail(tr("commands.ride.not_riding").arg(who));
        const Text what = g.display_name(vehicle);
        g.stop_riding(row);
        in.success(tr("commands.ride.dismount.success").arg(who).arg(what));
        return 1;
    }

    // ---- /rotate <target> (<rotation> | facing entity <facingEntity> [<facingAnchor>] | facing <facingLocation>)
    // RotateCommand: a rotation - "~" against the source's own (Coordinates.getRotation) - is the entity's from now on,
    // handed to Entity.forceSetRotation as what is added to the entity's own where it was written with "~"; `facing`
    // turns it as a teleport's does (LookAt.perform).
    static i32 rotate(Invocation& in) {
        Game& g = in.game;
        u32 slot;
        if (!entity(in, "target", slot)) return 0;
        if (const cmd::Value* rotation = in.value("rotation")) {
            const u32 row = g.ents_.by_slot(slot);
            const cmd::Coordinate& y = rotation->coords.c[0];
            const cmd::Coordinate& x = rotation->coords.c[1];
            const float yaw = static_cast<float>(y.relative ? y.value + static_cast<double>(in.source.yaw) : y.value);
            const float pitch = static_cast<float>(x.relative ? x.value + static_cast<double>(in.source.pitch) : x.value);
            g.force_set_rotation(row, y.relative ? yaw - g.ents_.yaw[row] : yaw, y.relative,
                                 x.relative ? pitch - g.ents_.pitch[row] : pitch, x.relative);
        } else {
            const cmd::Value* anchor = in.value("facingAnchor");
            u32 facing = kNone;
            double look[3] = {};
            if (in.has("facingEntity") && !facing_of(in, anchor && anchor->flag, facing, look)) return 0;
            if (const cmd::Value* location = in.value("facingLocation")) position(in, location->coords, look);
            g.look_at(g.ents_.by_slot(slot), look[0], look[1], look[2], in.source.from_eyes, facing, anchor && anchor->flag);
        }
        in.success(tr("commands.rotate.success").arg(g.display_name(g.ents_.by_slot(slot))));
        return 1;
    }

    // ---- /spectate [<target> [<player>]]
    // SpectateCommand: a spectator - the source, or the player named - looks through the target's eyes
    // (ServerPlayer.setCamera), or through its own again without one. Not through its own as another's, not as one who
    // is no spectator, not through what no client is ever shown (a marker: its type's clientTrackingRange is 0).
    // Only the source is told.
    static i32 spectate(Invocation& in) {
        Game& g = in.game;
        u32 target = kNone, player = kNone;
        // (The target is read: the line is run where the spectator is, and the target may be elsewhere.)
        cmd::Named watched;
        if (in.has("target")) {
            if (!entity_read(in, "target", watched)) return 0;
            target = slot_here(in, watched);
        }
        if (in.has("player") ? !one_player(in, "player", player) : !self(in, player, true)) return 0;
        const u32 pi = g.ents_.by_slot(player);
        if (target == player && target != kNone) return in.fail(tr("commands.spectate.self"));
        if (!g.players_[pi].spectator()) return in.fail(tr("commands.spectate.not_spectator").arg(g.display_name(pi)));
        if (in.has("target") && target == kNone) {
            // The target is in another dimension. ServerPlayer.setCamera: "teleportTo(camera's level, its place,
            // Set.of(), getYRot(), getXRot(), false)" - the spectator goes there, turned as it is, and looks
            // through it when it stands (Arrival::camera: whose eyes, by UUID).
            if (entity_type::kInfo[watched.type].tracking_range == 0)
                return in.fail(tr("commands.spectate.cannot_spectate").arg(Text::encoded(watched.shown)));
            Arrival a = g.exact_arrival(pi, watched.x, watched.y, watched.z, 0, g.ents_.yaw[pi], g.ents_.pitch[pi]);
            a.has_camera = true;
            a.camera = watched.uuid;
            if (g.game_stands(watched.game) || (g.dirty_[pi] & kLeaving))
                return in.fail(Text::literal("That dimension does not tick: nobody is sent there"));
            g.drop_camera(pi);  // (what it looked through until now is let go of without a word: setCamera says one thing)
            g.mark_leaving(pi, watched.game, a);
            in.success(tr("commands.spectate.success.started").arg(Text::encoded(watched.shown)), false);
            return 1;
        }
        const u32 row = target == kNone ? pi : g.ents_.by_slot(target);
        if (target != kNone && entity_type::kInfo[g.ents_.type[row]].tracking_range == 0)
            return in.fail(tr("commands.spectate.cannot_spectate").arg(g.display_name(row)));
        g.set_camera(pi, row);
        in.success(target != kNone ? tr("commands.spectate.success.started").arg(g.display_name(row))
                                   : tr("commands.spectate.success.stopped"),
                   false);
        return 1;
    }

    // ---- /setidletimeout <minutes>
    // SetPlayerIdleTimeoutCommand: who does nothing for so many minutes is thrown out (Game::kick_idle); 0 is never.
    // (Until the server stops: a dedicated server writes it into server.properties, and this one writes none.)
    static i32 setidletimeout(Invocation& in) {
        const i32 minutes = in.integer("minutes");
        in.game.idle_timeout_ = minutes;
        in.game.tell_hub(Setting::kIdleTimeout, minutes);
        if (minutes > 0)
            in.success(tr("commands.setidletimeout.success").arg(minutes));
        else
            in.success(tr("commands.setidletimeout.success.disabled"));
        return minutes;
    }

    // ---- /transfer <hostname> [<port> [<players>]]
    // TransferCommand: the players - the source without them - are sent to another server (transfer: a client leaves
    // for it and says there that it was sent), on port 25565 unless one is named. Each is counted.
    static i32 transfer(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("players")) {
            if (!players(in, "players", slots)) return 0;
        } else {
            u32 slot;
            if (!self(in, slot, true)) return 0;
            slots.push_back(slot);
        }
        const std::string host(in.string("hostname"));
        const i32 port = in.integer("port", 25565);
        Text first;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            g.send(pi, cb::Transfer{host, static_cast<u32>(port)});
            if (slot == slots[0]) first = g.display_name(pi);
        }
        const u32 n = static_cast<u32>(slots.size());
        return feedback(in, n, tr("commands.transfer.success.single").arg(std::move(first)).arg(host).arg(port),
                        [&](u32 all) { return tr("commands.transfer.success.multiple").arg(all).arg(host).arg(port); });
    }

    // ---- /stop
    static i32 stop(Invocation& in) {
        in.success(tr("commands.stop.stopping"));
        in.game.stop_requested_ = true;
        return 1;
    }

    // ---- /setblock <pos> <block> [destroy|keep|replace|strict]
    static i32 setblock(Invocation& in) {
        Game& g = in.game;
        BlockPos pos;
        if (!loaded_block_pos(in, "pos", pos)) return 0;
        const cmd::BlockArg& block = in.value("block")->block;
        if (!settable(in, block)) return 0;
        const bool strict = in.has("strict");
        if (in.has("keep") && !world::is_air(g.world_.block(pos.x, pos.y, pos.z))) return in.fail(tr("commands.setblock.failed"));
        bool place = true;
        if (in.has("destroy")) {
            g.destroy_block_with_drops(pos);
            place = !world::is_air(block.state) || !world::is_air(g.world_.block(pos.x, pos.y, pos.z));
        }
        // 2 | 256, or 2 | 816 for `strict`: clients, and never what the old block held.
        const u32 flags = kUpdateClients | kUpdateSkipContainer | (strict ? kUpdateKnownShape | kUpdateSkipOnPlace : 0u);
        const BlockState old = g.world_.block(pos.x, pos.y, pos.z);
        if (place && !g.place_block_input(pos, block, flags)) return in.fail(tr("commands.setblock.failed"));
        if (!strict) g.update_neighbours_on_block_set(pos, old);
        in.success([&] { return tr("commands.setblock.success").arg(pos.x).arg(pos.y).arg(pos.z); });
        return 1;
    }

    // ---- /fill <from> <to> <block> [outline|hollow|destroy|strict|keep|replace [<filter> [...]]]
    static i32 fill(Invocation& in) {
        Game& g = in.game;
        BlockPos a, b;
        if (!loaded_block_pos(in, "from", a) || !loaded_block_pos(in, "to", b)) return 0;
        const cmd::BlockArg& block = in.value("block")->block;
        if (!settable(in, block)) return 0;
        const BlockPos lo{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
        const BlockPos hi{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
        const i64 area = static_cast<i64>(hi.x - lo.x + 1) * (hi.y - lo.y + 1) * (hi.z - lo.z + 1);
        // (As many as somebody has said: whoever sets the rule to two thousand million may have that many laid in one tick.)
        if (const i32 most = g.max_block_modifications_; area > most)
            return in.fail(tr("commands.fill.toobig").arg(most).arg_long(area));
        const cmd::Value* filter = in.value("filter");
        const bool keep = in.has("keep"), strict = in.has("strict"), destroy = in.has("destroy");
        const bool outline = in.has("outline"), hollow = in.has("hollow");
        const u32 flags = kUpdateClients | kUpdateSkipContainer | (strict ? kUpdateKnownShape | kUpdateSkipOnPlace : 0u);
        // Vanilla loads the chunks it walks into; here the region is made ready first.
        for (i32 cz = lo.z >> 4; cz <= hi.z >> 4; ++cz)
            for (i32 cx = lo.x >> 4; cx <= hi.x >> 4; ++cx) g.world_.ticking(cx, cz);
        g.read_brought();
        cmd::BlockArg air;
        air.state = world::kAir;                              // FillCommand.HOLLOW_CORE
        std::vector<std::pair<BlockPos, BlockState>> placed;  // FillCommand.UpdatedPosition
        i32 count = 0;
        for (i32 z = lo.z; z <= hi.z; ++z) {  // BlockPos.betweenClosed: x runs fastest, then y, then z
            for (i32 y = lo.y; y <= hi.y; ++y) {
                for (i32 x = lo.x; x <= hi.x; ++x) {
                    const BlockPos pos{x, y, z};
                    const BlockState old = g.world_.block(x, y, z);
                    if (filter && !Land::matches(g, filter->block, pos, old)) continue;
                    if (keep && !world::is_air(old)) continue;
                    const bool affected = destroy && g.destroy_block_with_drops(pos);
                    const bool edge = x == lo.x || x == hi.x || y == lo.y || y == hi.y || z == lo.z || z == hi.z;
                    const cmd::BlockArg* what = edge || !(outline || hollow) ? &block : hollow ? &air : nullptr;
                    if (what && g.place_block_input(pos, *what, flags)) {
                        if (!strict) placed.push_back({pos, old});
                        ++count;
                    } else if (affected) {
                        ++count;
                    }
                }
            }
        }
        for (const auto& [pos, old] : placed) g.update_neighbours_on_block_set(pos, old);
        if (count == 0) return in.fail(tr("commands.fill.failed"));
        in.success([&] { return tr("commands.fill.success").arg(count); });
        return count;
    }

    // ---- /teleport ... (and /tp)
    // LookAt.LookAtEntity: the entity a teleport or a rotation turns its targets to - `facing`, its slot, where it
    // is here (Game::look_at reads where it stands when it turns them); else it is in another dimension, and
    // `look` is where it stood when it was found - its feet, or its eyes (EntityAnchorArgument.Anchor.apply).
    // (Vanilla's client is sent that entity's id, and finds no such entity in its level: it turns to the place
    // the packet carries. It is sent the place alone - an id of another dimension is another entity here.)
    static bool facing_of(Invocation& in, bool eyes, u32& facing, double look[3]) {
        cmd::Named at;
        if (!entity_read(in, "facingEntity", at)) return false;
        facing = slot_here(in, at);
        look[0] = at.x, look[1] = eyes ? at.y + static_cast<double>(at.eyes) : at.y, look[2] = at.z;
        return true;
    }
    // Each of them into another dimension, `go(row)`. What sat on one that went before it went with that and is gone from here
    // when its turn comes: nothing is done to it, and it is counted all the same (Entity.teleport: null of one that is removed).
    // A player is somebody still, wherever it is, and gets off what it came on to be where it is sent itself - so whichever of
    // the two is sent first, it stands there on its own feet when both have been: here it goes first.
    template <class Go>
    static void each_across(Game& g, const std::vector<u32>& slots, Go&& go) {
        for (const bool player : {true, false})
            for (const u32 slot : slots)
                if (const u32 row = g.ents_.by_slot(slot); row != kNone && (row < g.players_.size()) == player) go(row);
    }
    static i32 teleport_to_pos(Invocation& in, const std::vector<u32>& slots) {
        Game& g = in.game;
        const cmd::Coordinates& location = in.value("location")->coords;
        const cmd::Value* rotation = in.value("rotation");
        // LookAt: what the teleported are turned to afterwards - an entity (its feet, unless its
        // eyes are asked for) or a place. Found before anything moves, as vanilla's lambda reads
        // its arguments.
        const bool facing_entity = in.has("facingEntity"), facing_location = in.has("facingLocation");
        const cmd::Value* anchor = in.value("facingAnchor");
        u32 facing = kNone;
        double look[3] = {};
        if (facing_entity && !facing_of(in, anchor && anchor->flag, facing, look)) return 0;
        if (facing_location) position(in, in.value("facingLocation")->coords, look);
        double at[3];
        position(in, location, at);
        // TeleportCommand.getRelatives: what was written with "~" (or "^") moves relatively, and
        // keeps the entity's speed along it; a rotation that was not given is no change.
        u32 relatives = 0;
        for (u32 a = 0; a < 3; ++a)
            if (location.local || location.c[a].relative) relatives |= (kRelX | kRelDeltaX) << a;
        float yaw = 0, pitch = 0;
        if (!rotation) {
            relatives |= kRelYRot | kRelXRot;
        } else {  // Coordinates.getRotation: against the source's own
            const cmd::Coordinate& y = rotation->coords.c[0];
            const cmd::Coordinate& x = rotation->coords.c[1];
            yaw = static_cast<float>(y.relative ? y.value + static_cast<double>(in.source.yaw) : y.value);
            pitch = static_cast<float>(x.relative ? x.value + static_cast<double>(in.source.pitch) : x.value);
            relatives |= (y.relative ? kRelYRot : 0u) | (x.relative ? kRelXRot : 0u);
        }
        const Text first = in.heard() ? g.display_name(g.ents_.by_slot(slots[0])) : Text();
        // "teleportToPos(source, targets, source.getLevel(), ...)": the level is the source's - which under
        // `execute in` is another dimension. The targets are there a loop later
        // (docs/conventions/dimensions.md), and nobody is sent into a dimension that does not tick - said in
        // words of our own, before anybody moves.
        const u32 to = in.source.dimension;
        const bool across = to != g.dimension_;
        if (across) {
            if (g.game_stands(to)) return in.fail(Text::literal("That dimension does not tick: nobody is sent there"));
            if (!spawnable(at[0], at[1], at[2])) return in.fail(tr("commands.teleport.invalidPosition"));
            // TeleportCommand.getRelatives(destination, rotation, sameDimension = false): no part of the place is
            // an offset; what was written with "~" still keeps the entity's speed along it.
            relatives &= ~(kRelX | kRelY | kRelZ);
        }
        const auto turned = [&](u32 row) {
            if (facing_entity || facing_location)
                g.look_at(row, look[0], look[1], look[2], in.source.from_eyes, facing, anchor && anchor->flag);
        };
        if (across)
            each_across(g, slots, [&](u32 row) {
                const float turn = rotation ? yaw : g.ents_.yaw[row], tilt = rotation ? pitch : g.ents_.pitch[row];
                // (What is no player is another entity where it arrives, and the one that was here is gone:
                // nothing more is done to it - Game::teleport_entity_across.)
                if (row >= g.players_.size()) {
                    g.teleport_entity_across(row, to, at[0], at[1], at[2], relatives, turn, tilt);
                } else {
                    g.teleport_across(row, to, at[0], at[1], at[2], relatives, turn, tilt);
                    turned(row);
                }
            });
        else
            for (const u32 slot : slots) {
                const u32 row = g.ents_.by_slot(slot);
                if (row == kNone) continue;
                if (!g.perform_teleport(row, at[0], at[1], at[2], relatives, rotation ? yaw : g.ents_.yaw[row],
                                        rotation ? pitch : g.ents_.pitch[row]))
                    return in.fail(tr("commands.teleport.invalidPosition"));
                turned(row);
            }
        const u32 n = static_cast<u32>(slots.size());
        if (!in.heard()) return static_cast<i32>(n);
        const std::string x = text::java_format_double(at[0]), y = text::java_format_double(at[1]),
                          z = text::java_format_double(at[2]);
        return feedback(in, n, tr("commands.teleport.success.location.single").arg(first).arg(x).arg(y).arg(z),
                        [&](u32 all) { return tr("commands.teleport.success.location.multiple").arg(all).arg(x).arg(y).arg(z); });
    }
    // "teleportToEntity": to where the destination stands, turned as it is - in the level it is in
    // ("performTeleport(source, target, (ServerLevel)destination.level(), ...)"), which may be another dimension.
    static i32 teleport_to_entity(Invocation& in, const std::vector<u32>& slots) {
        Game& g = in.game;
        cmd::Named to;
        if (!entity_read(in, "destination", to)) return 0;
        const bool across = to.game != g.dimension_;
        if (across && g.game_stands(to.game)) return in.fail(Text::literal("That dimension does not tick: nobody is sent there"));
        const Text first = in.heard() ? g.display_name(g.ents_.by_slot(slots[0])) : Text();
        if (across)
            each_across(g, slots, [&](u32 row) {
                if (row >= g.players_.size())
                    g.teleport_entity_across(row, to.game, to.x, to.y, to.z, 0, to.yaw, to.pitch);
                else
                    g.teleport_across(row, to.game, to.x, to.y, to.z, 0, to.yaw, to.pitch);
            });
        else
            for (const u32 slot : slots)
                if (const u32 row = g.ents_.by_slot(slot);
                    row != kNone && !g.perform_teleport(row, to.x, to.y, to.z, 0, to.yaw, to.pitch))
                    return in.fail(tr("commands.teleport.invalidPosition"));
        const u32 n = static_cast<u32>(slots.size());
        if (!in.heard()) return static_cast<i32>(n);
        const Text where = Text::encoded(to.shown);
        return feedback(in, n, tr("commands.teleport.success.entity.single").arg(first).arg(where),
                        [&](u32 all) { return tr("commands.teleport.success.entity.multiple").arg(all).arg(where); });
    }
    static i32 teleport_cmd(Invocation& in) {
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!entities(in, "targets", slots)) return 0;
        } else {
            slots.resize(1);
            if (!self(in, slots[0])) return 0;
        }
        return in.has("destination") ? teleport_to_entity(in, slots) : teleport_to_pos(in, slots);
    }

    // ---- /give <targets> <item> [<count>]
    static i32 give(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const i32 count = in.integer("count", 1);
        // ItemInput.createItemStack(1): the item with the components that were spelled out.
        const ItemStack& prototype = in.value("item")->item.stack;
        if (std::string why; !prototype.empty() && !item::valid_stack(prototype, &why))
            return in.fail(tr("arguments.item.malformed").arg(why));
        // An empty stack (air) reports the default size, as ItemStack.getMaxStackSize does.
        const i32 max_stack = prototype.empty() ? 64 : static_cast<i32>(prototype.max_stack());
        if (count > max_stack * kGiveMaxStacks)
            return in.fail(
                tr("commands.give.failed.toomanyitems").arg(max_stack * kGiveMaxStacks).arg(item_display_name(prototype)));
        for (const u32 slot : slots) {  // (before anybody is given anything)
            const Player& p = g.players_[g.ents_.by_slot(slot)];
            if (!may_carry(p, prototype, static_cast<u32>((count + max_stack - 1) / max_stack)))
                return in.fail(Text::literal(p.name + " cannot carry that much data in items on this server"));
        }
        Text first;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            Player& p = g.players_[pi];
            for (i32 remaining = count; remaining > 0 && !prototype.empty();) {
                const i32 size = std::min(max_stack, remaining);
                remaining -= size;
                ItemStack stack = prototype.with_count(static_cast<u32>(size));
                // What went in whole is shown flying into the player (into a creative player
                // everything goes: what does not fit is gone). The rest lies at its feet, to be
                // picked up at once, and by nobody else (drop_at_feet).
                if (!p.menu.inv.add(-1, stack, p.instabuild()) || !stack.empty()) {
                    g.dirty_[pi] |= kMenuDirty | kEquipDirty;
                    g.drop_at_feet(pi, std::move(stack));
                    continue;
                }
                g.fake_item(pi, prototype);
                // SoundEvents.ITEM_PICKUP: ((random - random) * 0.7 + 1) * 2
                g.play_sound(gen::sound::kEntityItemPickup, cb::Sound::kSourcePlayers, g.ents_.x[pi], g.ents_.y[pi],
                             g.ents_.z[pi], 0.2f, ((g.random_float() - g.random_float()) * 0.7f + 1.0f) * 2.0f);
                g.tell_menu(pi);  // containerMenu.broadcastChanges
                g.dirty_[pi] |= kEquipDirty;
            }
            if (slot == slots[0]) first = g.display_name(pi);
        }
        const u32 n = static_cast<u32>(slots.size());
        return feedback(
            in, n, tr("commands.give.success.single").arg(count).arg(item_display_name(prototype)).arg(std::move(first)),
            [&](u32 all) { return tr("commands.give.success.multiple").arg(count).arg(item_display_name(prototype)).arg(all); });
    }

    // ---- /clear [<targets> [<item> [<maxCount>]]]
    // ClearInventoryCommands: what the predicate takes (everything, without one) in each target's
    // inventory, its crafting grid and on its cursor - counted, for a maxCount of 0, else taken
    // away, so many at the most. What is told is CommandResponseTracker's: the number of items,
    // with the one player that had any by name, else with how many had any (NON_ZERO); none at
    // all is an error that names the player where there was only one target (ANY).
    static i32 clear(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!players(in, "targets", slots)) return 0;
        } else {
            slots.resize(1);
            if (!self(in, slots[0], true)) return 0;
        }
        const cmd::Value* item = in.value("item");
        const cmd::Value* max_count = in.value("maxCount");
        const i32 limit = max_count ? max_count->integer : -1;
        const bool counting = limit == 0;
        const auto matches = [item](const ItemStack& s) { return !item || item->item.test(s); };
        i32 total = 0;
        u32 found = 0;  // the players something was found on
        Text only;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            Player& p = g.players_[pi];
            const i32 n = static_cast<i32>(p.menu.clear_matching(matches, counting, limit, g.menu_ctx(pi)));
            if (!counting) {
                g.apply_effects(pi);                      // (the grid's result, cell by cell)
                g.tell_menu(pi);                          // containerMenu.broadcastChanges
                p.menu.own_grid_changed(g.menu_ctx(pi));  // inventoryMenu.slotsChanged
                g.apply_effects(pi);
                g.dirty_[pi] |= kEquipDirty;  // (whoever sees it is shown what it holds and wears with its tick)
            }
            total += n;
            if (n != 0 && ++found == 1) only = g.display_name(pi);
        }
        // (ERROR_DISPATCH of ANY: of every target the command was given, wherever it is.)
        Text one;
        const u32 targets = given(in, "targets", slots, &one);
        const Text failed =
            targets == 1 ? tr("clear.failed.single").arg(std::move(one)) : tr("clear.failed.multiple").arg(targets);
        feedback(
            in, found,
            tr(counting ? "commands.clear.test.single" : "commands.clear.success.single").arg(total).arg(std::move(only)),
            [&](u32 all, i32 sum) {
                return tr(counting ? "commands.clear.test.multiple" : "commands.clear.success.multiple").arg(sum).arg(all);
            },
            &failed, total);
        return in.failed ? 0 : total;
    }

    // ---- /playsound <sound> [<source> [<targets> [<pos> [<volume> [<pitch> [<minVolume>]]]]]]
    static i32 playsound(Invocation& in) {
        Game& g = in.game;
        const std::string_view sound = in.string("sound");
        const i32 source = std::max(in.which(kSoundSources), 0);  // master, if none was named
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!players(in, "targets", slots)) return 0;
        } else if (in.source.is_player && g.elsewhere(in.source)) {
            in.away = true;  // (who runs it is in another dimension: the command is run there - Commands::self)
            return 0;
        } else if (const u32 pi = g.player_of(in.source); pi != kNone) {  // getCallingPlayerAsCollection(getPlayer())
            slots.push_back(g.ents_.slot[pi]);
        }
        double at[3] = {in.source.x, in.source.y, in.source.z};
        if (const cmd::Value* pos = in.value("pos")) position(in, pos->coords, at);
        const float volume = static_cast<float>(in.number("volume", 1.0)), pitch = static_cast<float>(in.number("pitch", 1.0));
        const float min_volume = static_cast<float>(in.number("minVolume", 0.0));
        // SoundEvent.getRange: 16 blocks, more for a volume above 1.
        const float range = volume > 1.0f ? 16.0f * volume : 16.0f;
        const double max_distance2 = static_cast<double>(range * range);
        const u64 seed = g.random();
        u32 heard = 0;
        Text first;
        if (in.source.dimension != g.dimension_) slots.clear();  // "if (player.level() == level)": the source's
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            const double dx = at[0] - g.ents_.x[pi], dy = at[1] - g.ents_.y[pi], dz = at[2] - g.ents_.z[pi];
            const double distance2 = dx * dx + dy * dy + dz * dz;
            double where[3] = {at[0], at[1], at[2]};
            float local_volume = volume;
            if (distance2 > max_distance2) {
                if (min_volume <= 0.0f) continue;
                // Too far to hear: played two blocks away in its direction, at the least volume.
                const double distance = std::sqrt(distance2);
                where[0] = g.ents_.x[pi] + dx / distance * 2.0;
                where[1] = g.ents_.y[pi] + dy / distance * 2.0;
                where[2] = g.ents_.z[pi] + dz / distance * 2.0;
                local_volume = min_volume;
            }
            g.send(pi, cb::SoundByName{sound, static_cast<u32>(source), where[0], where[1], where[2], local_volume, pitch, seed});
            if (heard++ == 0) first = g.display_name(pi);
        }
        const Text failed = tr("commands.playsound.failed");
        return feedback(
            in, heard, tr("commands.playsound.success.single").arg(sound).arg(std::move(first)),
            [&](u32 all) { return tr("commands.playsound.success.multiple").arg(sound).arg(all); }, &failed);
    }

    // ---- /stopsound <targets> [<source>|* [<sound>]]
    static i32 stopsound(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const i32 source = in.which(kSoundSources);
        const std::string_view sound = in.string("sound");
        cb::StopSound packet;
        if (source >= 0) packet.source = static_cast<u32>(source);
        packet.sound = sound;
        for (const u32 slot : slots) g.send(g.ents_.by_slot(slot), packet);
        std::string_view source_name = kSoundSources;
        for (i32 i = 0; i < source; ++i) source_name.remove_prefix(source_name.find('|') + 1);
        source_name = source_name.substr(0, source_name.find('|'));
        if (source >= 0)
            in.success(sound.empty() ? tr("commands.stopsound.success.source.any").arg(source_name)
                                     : tr("commands.stopsound.success.source.sound").arg(sound).arg(source_name));
        else
            in.success(sound.empty() ? tr("commands.stopsound.success.sourceless.any")
                                     : tr("commands.stopsound.success.sourceless.sound").arg(sound));
        return static_cast<i32>(slots.size());
    }

    // ---- /summon <entity> [<pos>]
    static i32 summon(Invocation& in) {
        Game& g = in.game;
        const cmd::Value& what = *in.value("entity");
        const u32 type = static_cast<u32>(what.integer);
        double at[3] = {in.source.x, in.source.y, in.source.z};
        if (const cmd::Value* pos = in.value("pos")) position(in, pos->coords, at);
        nbt::Doc doc;
        nbt::Tag tag{};
        if (const cmd::Value* nbt_value = in.value("nbt");
            nbt_value && doc.parse(nbt_value->tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            tag = doc.root();
        u32 slot;
        Text why;
        if (!Run::summon(g, type, what.text, at, tag, slot, why)) return in.fail(why);
        in.success([&] { return tr("commands.summon.success").arg(g.display_name(g.ents_.by_slot(slot))); });
        return 1;
    }

    // ---- /kill [<targets>]
    // KillCommand: Entity.kill of each - what lives dies of it, as of any hit; the rest is gone.
    static i32 kill(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!entities(in, "targets", slots)) return 0;
        } else {
            slots.resize(1);
            if (!self(in, slots[0])) return 0;
        }
        const Text first = in.heard() ? g.display_name(g.ents_.by_slot(slots[0])) : Text();
        for (const u32 slot : slots)
            if (const u32 row = g.ents_.by_slot(slot); row != kNone) g.kill(row);
        return feedback(in, static_cast<u32>(slots.size()), tr("commands.kill.success.single").arg(first),
                        [](u32 all) { return tr("commands.kill.success.multiple").arg(all); });
    }

    // ---- /effect clear [<targets> [<effect>]]
    // ---- /effect give <targets> <effect> [<seconds> | infinite] [<amplifier>] [<hideParticles>]
    // EffectCommands, of one effect or of a tag of them. What is told is how many effects came or went, and
    // CommandResponseTracker's count of the targets that is so of (NON_ZERO): one of them by its name, more by their number.
    // Of all effects at once (`clear` without one) it is that count alone.
    struct Tracked {
        u32 changed = 0;
        Text only;
    };
    static void track(Game& g, Tracked& t, u32 row, bool changed) {
        if (!changed) return;
        if (++t.changed == 1) t.only = g.display_name(row);
    }
    // getMobEffect, iterableResult: the one that is named, or those of the tag, in its order - which may be none.
    static std::vector<u16> effects_named(const cmd::Value& v) {
        std::vector<u16> out;
        if (v.flag)
            cmd::tag_members("minecraft:mob_effect", v.text, out);
        else
            out.push_back(static_cast<u16>(v.integer));
        return out;
    }
    // `sum`: how many effects came or went, over all of them; that none did for anybody is an error, which names the one target
    // there was, whatever it is, or says how many (ANY) - `asked`: how many effects it was about, which `give` says there.
    static i32 effect_feedback(Invocation& in, const std::vector<u32>& slots, const Tracked& t, i32 sum, std::string_view key,
                               const i32* asked) {
        const std::string k(key);
        Text first;
        const u32 all = sum == 0 ? given(in, "targets", slots, &first) : 0;
        Text failed;
        if (all != 0) {
            failed = tr(k + (all == 1 ? ".failed.single" : ".failed.multiple"));
            if (asked) failed.arg(*asked);
            all == 1 ? failed.arg(std::move(first)) : failed.arg(all);
        }
        feedback(
            in, t.changed, tr(k + ".success.single").arg(sum).arg(t.only),
            [&](u32 of, i32 n) { return tr(k + ".success.multiple").arg(n).arg(of); }, &failed, sum);
        return in.failed ? 0 : sum;
    }
    static i32 effect_clear(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!entities(in, "targets", slots)) return 0;
        } else {
            slots.resize(1);
            if (!self(in, slots[0])) return 0;
        }
        Tracked t;
        const cmd::Value* const named = in.value("effect");  // (the argument: the command itself is a literal of that name)
        if (!named) {
            for (const u32 slot : slots)
                if (const u32 row = g.ents_.by_slot(slot); row != kNone && g.living(row)) {
                    const bool changed = g.remove_all_effects(row);
                    track(g, t, g.ents_.by_slot(slot), changed);
                }
            const std::string k = "commands.effect.clear.everything";
            if (!in.heard()) return feedback(in, t.changed, {}, [](u32) { return Text(); }, &kNoEntity);
            const Text failed = tr(k + ".failed");
            return feedback(
                in, t.changed, tr(k + ".success.single").arg(t.only),
                [&](u32 all) { return tr(k + ".success.multiple").arg(all); }, &failed);
        }
        const std::vector<u16> effects = effects_named(*named);
        if (effects.empty()) return in.fail(tr("commands.effect.no_effects"));
        i32 sum = 0;
        for (const u32 slot : slots) {
            i32 removed = 0;
            for (const u16 effect : effects) {  // (asked for again each time: what one takes away may take somebody along)
                const u32 row = g.ents_.by_slot(slot);
                if (row == kNone || !g.living(row)) break;
                removed += g.remove_effect(row, effect);
            }
            sum = java_add(sum, removed);
            if (removed != 0) track(g, t, g.ents_.by_slot(slot), true);
        }
        if (!in.heard()) {
            feedback(in, t.changed, {}, [](u32) { return Text(); }, &kNoEntity, sum);
            return in.failed ? 0 : sum;
        }
        return effect_feedback(in, slots, t, sum, "commands.effect.clear.specific", nullptr);
    }
    static i32 effect_give(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!entities(in, "targets", slots)) return 0;
        const std::vector<u16> effects = effects_named(*in.value("effect"));
        if (effects.empty()) return in.fail(tr("commands.effect.no_effects"));
        // computeDurationInTicks: an instant effect lasts as many ticks as it was given seconds -
        // one, where it was given none - anything else twenty a second, thirty seconds, or for ever.
        const auto duration = [&](u32 effect) {
            const bool instant = gen::effect::kInfo[effect].instantaneous;
            if (!in.has("seconds") && !in.has("infinite")) return instant ? 1 : 600;
            const i32 seconds = in.has("infinite") ? -1 : in.integer("seconds");
            return instant || seconds == -1 ? seconds : seconds * 20;
        };
        const u32 amplifier = in.has("amplifier") ? static_cast<u32>(in.integer("amplifier")) : 0;
        const cmd::Value* hide = in.value("hideParticles");
        // "new MobEffectInstance(effect, duration, amplifier, false, particles)": the icon goes with the particles.
        const u8 flags = hide && hide->flag ? 0 : entity::Effect::kVisible | entity::Effect::kShowIcon;
        const u32 source = g.entity_of(in.source);
        const u32 by = source == kNone ? kNone : g.ents_.slot[source];
        Tracked t;
        i32 sum = 0;
        for (const u32 slot : slots) {
            i32 added = 0;
            for (const u16 effect : effects) {
                const u32 row = g.ents_.by_slot(slot);
                if (row == kNone || !g.living(row)) break;
                added += g.add_effect(row, {duration(effect), static_cast<u8>(effect), static_cast<u8>(amplifier), flags}, by);
            }
            sum = java_add(sum, added);
            if (added != 0) track(g, t, g.ents_.by_slot(slot), true);
        }
        if (!in.heard()) {
            feedback(in, t.changed, {}, [](u32) { return Text(); }, &kNoEntity, sum);
            return in.failed ? 0 : sum;
        }
        const i32 asked = static_cast<i32>(effects.size());
        return effect_feedback(in, slots, t, sum, "commands.effect.give", &asked);
    }

    // ---- /damage <target> <amount> [<damageType> [at <location> | by <entity> [from <cause>]]]
    // DamageCommand: one hit of that kind - from a place, or by an entity (what hit) on behalf of
    // another (who is to blame; the same, unless it says so).
    static i32 damage(Invocation& in) {
        Game& g = in.game;
        u32 target;
        if (!entity(in, "target", target)) return 0;
        const float amount = static_cast<float>(in.number("amount"));
        DamageSource source;
        source.type = in.has("damageType") ? static_cast<u32>(in.integer("damageType")) : entity::dmg::kGeneric;
        if (in.has("location")) {
            source.has_position = true;
            position(in, in.value("location")->coords, source.pos);
        } else if (in.has("entity")) {
            // (What hits and who is to blame are read: the line is run where the target is, and either may be in
            // another dimension. A hit by one there is refused, before anything is hurt - never half done.)
            cmd::Named direct, cause;
            if (!entity_read(in, "entity", direct)) return 0;
            if (in.has("cause") && !entity_read(in, "cause", cause)) return 0;
            source.direct = slot_here(in, direct);
            source.cause = in.has("cause") ? slot_here(in, cause) : source.direct;
            if (source.direct == kNone || source.cause == kNone)
                return in.fail(Text::literal("The entity that deals the damage is in another dimension"));
        }
        const u32 row = g.ents_.by_slot(target);
        const Text name = g.display_name(row);
        if (!g.hurt(row, source, amount)) return in.fail(tr("commands.damage.invulnerable"));
        in.success(tr("commands.damage.success").arg(amount).arg(name));
        return 1;
    }

    // ---- /locate structure <structure> (server/commands/locate.cpp: the answer comes when a worker has searched)
    static i32 locate_structure(Invocation& in) {
        const cmd::Value& asked = *in.value("structure");
        return in.game.locate_structure(in, asked.text, asked.flag);
    }
    // ---- /locate biome <biome>
    static i32 locate_biome(Invocation& in) {
        const cmd::Value& asked = *in.value("biome");
        return in.game.locate_biome(in, asked.text, asked.flag, Land::biomes_named(asked));
    }
    // ---- /locate poi <poi>
    static i32 locate_poi(Invocation& in) {
        const cmd::Value& asked = *in.value("poi");
        return in.game.locate_poi(in, asked.text, asked.flag, static_cast<u32>(asked.integer));
    }

    // ---- /list [uuids]
    // SeedCommand: the world's seed, in brackets, green, and copied when it is clicked
    // (ComponentUtils.copyOnClickText). What it returns is the seed as an int.
    static i32 seed(Invocation& in) {
        const i64 seed = in.game.info_.seed;
        const std::string digits = std::to_string(seed);
        in.success(tr("commands.seed.success")
                       .arg(tr("chat.square_brackets")
                                .arg(Text::literal(digits)
                                         .color(Color::kGreen)
                                         .copy_to_clipboard(digits)
                                         .hover_text(tr("chat.copy.click"))
                                         .insertion(digits))),
                   false);
        return static_cast<i32>(seed);
    }

    static i32 list(Invocation& in) {
        Game& g = in.game;
        const bool uuids = in.has("uuids");
        // PlayerList.getPlayers: of every level, in the order of that list - who joined first, and who came back from
        // death as if it had joined then. This game's players, and the roster's rows of the others'.
        struct Listed {
            u64 since;
            u32 seat;
            Text name;
        };
        std::vector<Listed> listed;
        const auto shown = [&](const std::string& name, Uuid uuid) {
            if (uuids) return tr("commands.list.nameAndId").arg(Text::literal(name)).arg(text::uuid_string(uuid));
            return g.player_display_name(name, uuid);
        };
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            listed.push_back({g.players_[pi].listed_ns, g.ents_.slot[pi], shown(g.players_[pi].name, g.players_[pi].uuid)});
        g.others_.each_seat(
            [&](u32 seat, const Roster::Row& row) { listed.push_back({row.listed_ns, seat, shown(row.name, row.uuid)}); });
        std::sort(listed.begin(), listed.end(),
                  [](const Listed& a, const Listed& b) { return a.since != b.since ? a.since < b.since : a.seat < b.seat; });
        std::vector<Text> each;
        for (Listed& l : listed) each.push_back(std::move(l.name));
        const u32 n = static_cast<u32>(each.size());
        Text names;  // ComponentUtils.formatList: the one name, or all of them with grey commas between
        if (n == 1) names = std::move(each[0]);
        for (u32 i = 0; i < n && n > 1; ++i) {
            if (i) names.append(Text::literal(", ").color(Color::kGray));
            names.append(std::move(each[i]));
        }
        in.success(tr("commands.list.players").arg(n).arg(g.s_.max_players).arg(std::move(names)), false);
        return static_cast<i32>(n);
    }

    // ---- what is said: /say, /me, /msg (/tell, /w), /teammsg (/tm)
    // MessageArgument.Message.toComponent: the text, with every selector in it replaced by the
    // names of whom it finds - for a source that may use selectors; the others had none read.
    static Text message_component(Invocation& in, std::string_view name) {
        Game& g = in.game;
        const cmd::Value& v = *in.value(name);
        const std::string_view text = v.text;
        if (v.parts.empty()) return Text::literal(text);
        Text out = Text::literal(text.substr(0, v.parts[0].start));
        u32 read_to = v.parts[0].start;
        std::vector<u32> slots;
        for (const cmd::MessagePart& part : v.parts) {
            if (read_to < part.start) out.append(text.substr(read_to, part.start - read_to));
            // Part.toComponent: EntitySelector.joinNames(findEntities) - of every dimension, where the line was
            // run by more than this game (each name as the game that has it wrote it), or the list of who is online says it.
            cmd::NamedList named;
            const cmd::NamedList* list = in.named_for(part.selector);
            if (!list && g.others_.count() != 0) {
                g.name_here(part.selector, in.source, false, named);
                g.name_listed(part.selector, in.source, named);
                g.choose(part.selector, in.source, false, named);
                list = &named;
            }
            if (list) {
                out.append(join_names(*list));
            } else {
                g.select(part.selector, in.source, false, slots);
                const Gone* const gone = UNLIKELY(slots.empty()) ? g.gone_self(part.selector, in.source) : nullptr;
                out.append(gone ? g.called(*gone).shown : g.join_names(slots));
            }
            read_to = part.end;
        }
        if (read_to < text.size()) out.append(text.substr(read_to));
        return out;
    }
    // Game::join_names (ComponentUtils.formatList) of names that may be of another dimension: the one name, or all
    // of them with grey commas between.
    static Text join_names(const cmd::NamedList& list) {
        if (list.all.size() == 1) return Text::encoded(list.all[0].shown);
        Text names;
        for (usize i = 0; i < list.all.size(); ++i) {
            if (i) names.append(Text::literal(", ").color(Color::kGray));
            names.append(Text::encoded(list.all[i].shown));
        }
        return names;
    }
    // MessageArgument.resolveChatMessage: what its player said, where the line came as one that signs its arguments (whoever
    // `execute as` has say it: the words are theirs who signed them) - and nobody's otherwise: the console's, a command block's,
    // a line that came as a plain chat_command.
    static ChatMessage chat_message(Invocation& in, std::string_view name) {
        const cmd::Value& v = *in.value(name);
        ChatMessage m;
        m.content = v.text;
        if (const chat::SignedArguments::One* const said = in.source.signing ? in.source.signing->find(name) : nullptr) {
            m.sender = said->sender;
            m.content = said->content;
            m.proof = said->proof;
        }
        // withUnsignedContent: only what differs from the text as it was typed.
        m.decorated = !v.parts.empty() || m.content != v.text;
        if (m.decorated) m.shown = message_component(in, name);
        return m;
    }
    static Text source_name(const Invocation& in) { return in.game.shown_name(in.source); }  // CommandSourceStack.getDisplayName
    static i32 say(Invocation& in) {
        in.game.broadcast_chat(chat_message(in, "message"), reg::chat_type::kSayCommand, source_name(in));
        return 1;
    }
    static i32 me(Invocation& in) {
        in.game.broadcast_chat(chat_message(in, "action"), reg::chat_type::kEmoteCommand, source_name(in));
        return 1;
    }
    static i32 msg(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        // (Of who may run no commands: whom the name means who is in another dimension is told by mail - Game::carry_out.)
        std::vector<const cmd::Named*> away;
        const cmd::NamedList* const list = in.part ? nullptr : in.named_for(in.value("targets")->selector);
        for (usize i = 0; list && i < list->all.size(); ++i)
            if (list->all[i].game != g.dimension_) away.push_back(&list->all[i]);
        if (!away.empty())
            here(in, *list, slots);
        else if (!players(in, "targets", slots))
            return 0;
        const ChatMessage m = chat_message(in, "message");
        const Text name = source_name(in);
        for (const cmd::Named* const n : away) {
            const Text target = Text::encoded(n->shown);
            g.command_chat(in.source, m, reg::chat_type::kMsgCommandOutgoing, name, &target);
            g.mail_chat(*n, m, reg::chat_type::kMsgCommandIncoming, name);
        }
        for (const u32 slot : slots) {
            const u32 to = g.ents_.by_slot(slot);
            const Text target = g.display_name(to);
            // CommandSourceStack.sendChatMessage: a player is sent the words back as "You whisper to ...", in the dimension it
            // is in; the console (a command block) is told them as a system message.
            g.command_chat(in.source, m, reg::chat_type::kMsgCommandOutgoing, name, &target);
            g.send_chat(to, m, reg::chat_type::kMsgCommandIncoming, name, nullptr);
        }
        return static_cast<i32>(slots.size() + away.size());
    }
    // TeamMsgCommand: whoever runs it is an entity that is of a team (Teams::message says who reads it, and how).
    static i32 teammsg(Invocation& in) {
        Game& g = in.game;
        u32 slot;
        if (!self(in, slot)) return 0;
        const u32 row = g.ents_.by_slot(slot);
        if (g.team_of(row) == 0) return in.fail(tr("commands.teammsg.failed.noteam"));
        return Teams::message(g, row, chat_message(in, "message"), source_name(in));
    }
    // ---- /team (server/commands/team.cpp)
    static i32 team(Invocation& in) {
        u32 slot = kNone;
        // `join <team>`: "Collections.singleton(source.getEntityOrException())", behind the team ("TeamArgument.getTeam").
        if (in.has("join") && !in.has("members")) {
            Team joins;
            if (!Teams::named(in, "team", joins) || !self(in, slot)) return 0;
        }
        return Teams::command(in, slot);
    }

    // ---- /time (TimeCommand): about a world clock - the one of the source's dimension, or the
    // one named after "of". Every change of a clock goes to everyone at once (modifyClock).
    static bool clock_of(Invocation& in, u32& clock) {
        if (const cmd::Value* named = in.value("clock")) {
            clock = static_cast<u32>(named->integer);
            return true;
        }
        clock = default_clock(in.game.dim_.type);  // getDefaultClock: of the source's level - this game's
        if (clock != ~0u) return true;
        in.fail(tr("commands.time.no_default_clock").arg(in.game.dim_.name));
        return false;
    }
    static i32 wrap_time(i64 ticks) { return static_cast<i32>(ticks % 2147483647ll); }
    static i32 time_set(Invocation& in) {
        Game& g = in.game;
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        Clock& c = g.clocks_[clock];
        const i32 ticks = in.integer("time");
        if (c.total_ticks == ticks) return in.fail(tr("commands.time.set.already_at_time").arg(clock_name(clock)).arg(ticks));
        c.total_ticks = ticks;
        c.partial_tick = 0;
        g.clock_changed(clock);
        in.success(tr("commands.time.set.absolute").arg(clock_name(clock)).arg(ticks));
        return ticks;
    }
    static i32 time_marker(Invocation& in) {
        Game& g = in.game;
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        Clock& c = g.clocks_[clock];
        const std::string_view marker = in.string("timemarker"), name = clock_name(clock);
        const Move moved = move_to_marker(c, clock, marker);
        g.clock_changed(clock);  // (moveToTimeMarker goes through modifyClock whatever comes of it)
        // The two complaints name their two things in opposite orders: vanilla's own.
        if (moved == Move::kNoMarker) return in.fail(tr("commands.time.no_time_marker_found").arg(marker).arg(name));
        if (moved == Move::kNotMoved) return in.fail(tr("commands.time.set.already_at_time_marker").arg(name).arg(marker));
        in.success(tr("commands.time.set.time_marker").arg(name).arg(marker));
        return wrap_time(c.total_ticks);
    }
    static i32 time_add(Invocation& in) {
        Game& g = in.game;
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        Clock& c = g.clocks_[clock];
        c.total_ticks = std::max<i64>(c.total_ticks + in.integer("time"), 0);
        g.clock_changed(clock);
        in.success(tr("commands.time.set.absolute").arg(clock_name(clock)).arg_long(c.total_ticks));
        return wrap_time(c.total_ticks);
    }
    static i32 time_pause(Invocation& in) {  // ...and resume
        Game& g = in.game;
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        Clock& c = g.clocks_[clock];
        const bool paused = in.has("pause");
        if (c.paused == paused)
            return in.fail(
                tr(paused ? "commands.time.pause.already_paused" : "commands.time.pause.already_running").arg(clock_name(clock)));
        c.paused = paused;
        g.clock_changed(clock);
        in.success(tr(paused ? "commands.time.pause" : "commands.time.resume").arg(clock_name(clock)));
        return 1;
    }
    static i32 time_rate(Invocation& in) {
        Game& g = in.game;
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        Clock& c = g.clocks_[clock];
        const float rate = static_cast<float>(in.number("rate"));
        if (c.rate == rate) return in.fail(tr("commands.time.rate.already_same").arg(clock_name(clock)).arg(rate));
        c.rate = rate;
        g.clock_changed(clock);
        in.success(tr("commands.time.rate").arg(clock_name(clock)).arg(rate));
        return 1;
    }
    static i32 time_query(Invocation& in) {
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        const i64 ticks = in.game.clocks_[clock].total_ticks;
        in.success(tr("commands.time.query.absolute").arg(clock_name(clock)).arg_long(ticks), false);
        return wrap_time(ticks);
    }
    // Where a timeline is in its period ("query day": the time of day), or how many periods have
    // passed ("query day repetition": the day).
    static i32 time_query_timeline(Invocation& in) {
        u32 clock;
        if (!clock_of(in, clock)) return 0;
        const u32 timeline = static_cast<u32>(in.integer("timeline"));
        if (timeline_clock(timeline) != clock)
            return in.fail(tr("commands.time.wrong_timeline_for_clock").arg(timeline_name(timeline)).arg(clock_name(clock)));
        const i64 total = in.game.clocks_[clock].total_ticks;
        const bool repetitions = in.has("repetition");
        const i64 answer = repetitions ? timeline_repetitions(timeline, total) : timeline_ticks(timeline, total);
        in.success(tr(repetitions ? "commands.time.query.timeline.repetitions" : "commands.time.query.timeline")
                       .arg(timeline_name(timeline))
                       .arg_long(answer),
                   false);
        return wrap_time(answer);
    }
    static i32 time_query_gametime(Invocation& in) {
        const i64 time = static_cast<i64>(in.game.time_);
        in.success(tr("commands.time.query.gametime").arg_long(time), false);
        return wrap_time(time);
    }

    // ---- /tick query | rate <rate> | step [stop | <time>] | sprint (stop | <time>) | unfreeze | freeze
    // TickCommand. The numbers are strings in vanilla too: String.format("%.1f").
    static std::string ns_as_ms(u64 ns) {  // nanosToMilisString
        return base::java_format_fixed(static_cast<double>(static_cast<float>(ns) / 1e6f), 1);
    }
    static i32 tick_query(Invocation& in) {
        Game& g = in.game;
        const TickRate& rate = g.rate_;
        const u64 average = g.average_tick_ns();
        const std::string busy = ns_as_ms(average);
        const std::string per_second = base::java_format_fixed(static_cast<double>(rate.rate), 1);
        if (rate.sprinting()) {
            in.success(tr("commands.tick.status.sprinting"), false);
            in.success(tr("commands.tick.query.rate.sprinting").arg(per_second).arg(busy), false);
        } else {
            in.success(tr(rate.frozen                  ? "commands.tick.status.frozen"
                          : rate.ns_per_tick < average ? "commands.tick.status.lagging"
                                                       : "commands.tick.status.running"),
                       false);
            in.success(tr("commands.tick.query.rate.running").arg(per_second).arg(busy).arg(ns_as_ms(rate.ns_per_tick)), false);
        }
        u64 samples[kTickSamples];
        std::copy(std::begin(g.tick_times_), std::end(g.tick_times_), samples);
        std::sort(std::begin(samples), std::end(samples));
        in.success(tr("commands.tick.query.percentiles")
                       .arg(ns_as_ms(samples[kTickSamples / 2]))
                       .arg(ns_as_ms(samples[static_cast<u32>(kTickSamples * 0.95)]))
                       .arg(ns_as_ms(samples[static_cast<u32>(kTickSamples * 0.99)]))
                       .arg(static_cast<i32>(kTickSamples)),
                   false);
        return static_cast<i32>(rate.rate);
    }
    static i32 tick_rate(Invocation& in) {
        const float rate = static_cast<float>(in.number("rate"));
        in.game.set_tick_rate(rate);
        in.success(tr("commands.tick.rate.success").arg(base::java_format_fixed(static_cast<double>(rate), 1)));
        return static_cast<i32>(rate);
    }
    static i32 tick_step(Invocation& in) {
        const i32 advance = in.integer("time", 1);
        if (!in.game.step_game_if_paused(advance)) return in.fail(tr("commands.tick.step.fail"));
        in.success(tr("commands.tick.step.success").arg(advance));
        return 1;
    }
    static i32 tick_step_stop(Invocation& in) {
        if (!in.game.stop_stepping()) return in.fail(tr("commands.tick.step.stop.fail"));
        in.success(tr("commands.tick.step.stop.success"));
        return 1;
    }
    static i32 tick_sprint(Invocation& in) {
        if (in.game.request_game_to_sprint(in.integer("time"))) in.success(tr("commands.tick.sprint.stop.success"));
        in.success(tr("commands.tick.status.sprinting"));
        return 1;
    }
    static i32 tick_sprint_stop(Invocation& in) {
        if (!in.game.stop_sprinting(in)) return in.fail(tr("commands.tick.sprint.stop.fail"));
        in.success(tr("commands.tick.sprint.stop.success"));
        return 1;
    }
    static i32 tick_freeze(Invocation& in) {  // ...and unfreeze
        Game& g = in.game;
        const bool freeze = in.has("freeze");
        if (freeze) {
            if (g.rate_.sprinting()) g.stop_sprinting(in);
            if (g.rate_.stepping_forward()) g.stop_stepping();
        }
        g.set_frozen(freeze);
        in.success(tr(freeze ? "commands.tick.status.frozen" : "commands.tick.status.running"));
        return freeze ? 1 : 0;
    }

    // ---- /data (server/commands/data.cpp)
    // BlockDataAccessor.PROVIDER, EntityDataAccessor's and StorageDataAccessor's, by the argument's type. What the line reads -
    // its `source` - may be an entity that is in another dimension: that one's tag has come with it (Game::name_here).
    static bool data_at(Invocation& in, std::string_view name, DataTarget& out, DataWhole& brought) {
        const cmd::Value& v = *in.value(name);
        if (v.type == cmd::Type::kStorage) {
            out.kind = DataTarget::kStorage;
            out.storage = v.text;
            return true;
        }
        if (v.type == cmd::Type::kBlockPos) {
            out.kind = DataTarget::kBlock;
            if (!loaded_block_pos(in, name, out.pos)) return false;
            in.game.block_entity_at(out.pos);  // (DataAccess::whole only looks)
            return true;
        }
        out.kind = DataTarget::kEntity;
        if (name != "source") return entity(in, name, out.slot);
        cmd::Named whose;
        if (!entity_read(in, name, whose)) return false;
        out.slot = slot_here(in, whose);
        if (out.slot != kNone) return true;
        return DataAccess::hold(whose.stacks, brought) ||
               in.fail(Text::literal("What this entity has is too much to bring from one dimension to another"));
    }
    static i32 data(Invocation& in) { return DataAccess::command(in, &data_at); }

    // ---- /tellraw <targets> <message>
    // (ComponentUtils.resolve fills in what a component asks the server for: a score, whom a selector names, what somebody has.)
    static i32 tellraw(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const std::vector<u8>& written = in.value("message")->tag;
        std::vector<u8> message = written;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            // getResolvedComponent(context, "message", player): each has a score of its own where it says "*"
            if (UNLIKELY(text::holds_score(written)) && !Scores::resolved(in, "message", message, pi)) return 0;
            if (g.chat_visibility_[pi] != sb::ClientInformation::kChatHidden)  // ServerPlayer.sendSystemMessage
                try_write_packet(g.out(pi), g.players_[pi].threshold,
                                 cb::SystemChatComponent{{message.data(), static_cast<u32>(message.size())}, false});
        }
        return static_cast<i32>(slots.size());
    }

    // ---- /item (replace|fill|override) (entity <target>|block <target>) <slots> from (entity <source>|block <source>)
    //      <sourceSlots> [<modifier>], ... with <item> [<count>]; /item modify (entity <target>|block <target>) <slots>
    //      <modifier>
    // ItemCommands, EntityItemAccessor and BlockItemAccessor (26.4): `replace` puts each stack in once, `fill` begins again when
    // they are used up, `override` empties the slots there are no more stacks for. Whose slots, and what setting one does, is
    // Game::Slots; which slots an argument means is SlotCollection.
    //
    // An argument is an entity's or a block's by its type (both are called `target`, and `source`).
    static bool of_block(const Invocation& in, std::string_view name) { return in.value(name)->type == cmd::Type::kBlockPos; }
    static constexpr std::string_view kTooMuchToBring = "These stacks are too much to bring from one dimension to another";
    // BlockItemAccessor.getContainer: asked when its slots are, not when the place is read.
    static bool item_container(Invocation& in, BlockPos pos, std::string_view not_one) {
        switch (Slots::OfBlock(in.game, pos).look()) {
            case Slots::OfBlock::kContainer: return true;
            case Slots::OfBlock::kPending:
                return in.fail(
                    Text::literal("What lies in there is not known yet: a map in it leads to a place that is looked for"));
            default: return in.fail(tr(not_one).arg(pos.x).arg(pos.y).arg(pos.z));
        }
    }
    // LootContextParams.THIS_ENTITY, whose slots a source may ask for: who runs the line. It has to be here, and so has to be
    // everybody it is asked for (`all_here`) - vanilla has them all in one place.
    static bool item_self(Invocation& in, const SlotSource& asks, bool all_here, u32& slot) {
        slot = kNone;
        if (!asks.asks_who_runs_it(in.game.library_.get()) || in.source.entity == 0) return true;
        if (!all_here || in.game.elsewhere(in.source))
            return in.fail(Text::literal("The slots of who runs this are not reached from another dimension"));
        const u32 row = in.game.entity_of(in.source);
        if (row != kNone) slot = in.game.ents_.slot[row];
        return true;
    }
    static SlotOwners item_owners(Game& g, SlotHolder& of, SlotHolder* self) {
        return {g.library_.get(), &of, self, {}, nullptr, g.loot_work_};
    }
    static void item_copies(Game& g, const SlotSource& source, SlotHolder& of, u32 self, std::vector<ItemStack>& out) {
        Slots::OfEntity runs(g, self);
        SlotCollection(source, item_owners(g, of, self != kNone ? &runs : nullptr)).copies(out);
    }
    // What a modifier may cost is no more than the thread stands still for.
    static bool item_spent(Invocation& in) {
        Tables::too_much(in);
        return false;
    }
    // ItemCommands.getItems: copies of what lies in the slots of all it names, each changed by the modifier.
    // False with nothing said: it is a map to somewhere, and the line waits until that is found (Tables::wait_for_maps).
    static bool item_source(Invocation& in, std::vector<ItemStack>& out) {
        Game& g = in.game;
        const cmd::Value& where = *in.value("sourceSlots");
        u32 self;
        if (of_block(in, "source")) {
            BlockPos pos;
            if (!loaded_block_pos(in, "source", pos) || !item_self(in, *where.slots, true, self) ||
                !item_container(in, pos, "commands.item.source.not_a_container"))
                return false;
            Slots::OfBlock its(g, pos);
            item_copies(g, *where.slots, its, self, out);
        } else if (const cmd::NamedList* list = in.named_for(in.value("source")->selector)) {
            if (list->all.empty()) return in.fail(tr("argument.entity.notfound.entity"));
            const bool all_here =
                std::all_of(list->all.begin(), list->all.end(), [&](const cmd::Named& n) { return n.game == g.dimension_; });
            if (!item_self(in, *where.slots, all_here, self)) return false;
            for (const cmd::Named& n : list->all) {
                if (n.game == g.dimension_) {  // (found a moment ago: name_everywhere)
                    Slots::OfEntity its(g, n.slot);
                    item_copies(g, *where.slots, its, self, out);
                } else if (n.stacks.empty()) {
                    return in.fail(Text::literal(kTooMuchToBring));
                } else {
                    Slots::unpack(n.stacks, out);
                }
            }
        } else {
            std::vector<u32> slots;
            if (!entities(in, "source", slots) || !item_self(in, *where.slots, true, self)) return false;
            for (const u32 slot : slots) {
                Slots::OfEntity its(g, slot);
                item_copies(g, *where.slots, its, self, out);
            }
        }
        if (const cmd::Value* how = in.value("modifier")) {
            Tables::Asked asked(g, Tables::kTheLine);
            Tables::source_of(asked, in.source);
            for (ItemStack& s : out) s = modified(*how->modifier, s, asked.ctx);
            if (asked.ctx.spent()) return item_spent(in);
            if (Tables::wait_for_maps(in, asked)) return false;
        }
        if (out.empty() && !in.has("override"))  // (requireNonEmptySlotSource: `override` puts nothing everywhere, then)
            return in.fail(where.text.empty() ? tr("commands.item.source.no_such_slot.unnamed")
                                              : tr("commands.item.source.no_such_slot").arg(where.text));
        return true;
    }
    // ItemInput.createItemStack(count)
    static bool item_given(Invocation& in, ItemStack& out) {
        const ItemStack& prototype = in.value("item")->item.stack;
        const i32 count = in.integer("count", 1);
        const i32 most = prototype.empty() ? 64 : static_cast<i32>(prototype.max_stack());
        if (count > most)
            return in.fail(tr("arguments.item.overstacked").arg(world::item_name(in.value("item")->item.item)).arg(most));
        if (std::string why; !prototype.empty() && !item::valid_stack(prototype, &why))
            return in.fail(tr("arguments.item.malformed").arg(why));
        out = prototype.with_count(static_cast<u32>(count));
        return true;
    }
    static i32 item(Invocation& in) {
        Game& g = in.game;
        const cmd::Value& where = *in.value("slots");
        const bool block = of_block(in, "target"), changes = in.has("modify");
        std::vector<u32> slots;
        BlockPos pos{};
        if (block ? !loaded_block_pos(in, "target", pos) : !entities(in, "target", slots)) return 0;
        // What is put there, found once for everybody.
        ItemProvider items;
        items.kind = in.has("fill") ? ItemProvider::kCycle : in.has("override") ? ItemProvider::kOrEmpty : ItemProvider::kOnce;
        const bool known = in.value("item") != nullptr;
        if (known) {
            if (!item_given(in, items.items.emplace_back())) return 0;
        } else if (in.stacks) {
            Slots::unpack(*in.stacks, items.items);
        } else if (!changes && !item_source(in, items.items)) {
            return 0;
        }
        const ItemStack given = known ? items.items[0] : ItemStack();
        u32 self;
        if (!item_self(in, *where.slots, in.part == nullptr, self) ||
            (block && !item_container(in, pos, "commands.item.target.not_a_container")))
            return 0;
        // What it costs, and which maps it makes, is found out with copies: a slot that is changed is not changed back. That has
        // half of what the line may cost, so that there is as much for doing it.
        LootWork* const work = g.loot_work_;
        const i64 whole = work ? work->left : 0;
        if (changes && !Tables::again(g)) {
            if (work) work->left = whole / 2;
            std::vector<ItemStack> all;
            if (block) {
                Slots::OfBlock its(g, pos);
                item_copies(g, *where.slots, its, self, all);
            }
            for (const u32 slot : slots) {
                Slots::OfEntity its(g, slot);
                item_copies(g, *where.slots, its, self, all);
            }
            Tables::Asked dry(g, Tables::kTheLine);
            Tables::source_of(dry, in.source);
            for (const ItemStack& s : all) modified(*in.value("modifier")->modifier, s, dry.ctx);
            if (dry.ctx.spent()) return item_spent(in);
            if (Tables::wait_for_maps(in, dry)) return 0;
            if (work) work->left += whole - whole / 2;
        }
        Tables::Asked asked(g, Tables::kTheLine);  // applyModifier's one context, for all of them
        if (changes) Tables::source_of(asked, in.source);
        // CommandResponseTracker: how many slots were set, of how many - and the one, if it is one.
        i32 total = 0, selected = 0;
        u32 counted = 0;
        Text only;
        const auto carry_out = [&](SlotHolder& its) {
            Slots::OfEntity runs(g, self);
            const SlotCollection meant(*where.slots, item_owners(g, its, self != kNone ? &runs : nullptr));
            if (changes)
                return meant.modify(
                    [&](const ItemStack& s) {
                        ItemStack made = modified(*in.value("modifier")->modifier, s, asked.ctx);
                        return asked.ctx.spent() ? s : made;  // (it drew more than the first time: what is not made is as it was)
                    },
                    selected);
            items.restart();
            return meant.replace(items, selected);
        };
        if (block) {
            Slots::OfBlock its(g, pos);
            total = carry_out(its);
            counted = total != 0;
        }
        for (const u32 slot : slots) {
            Slots::OfEntity its(g, slot);
            const i32 n = carry_out(its);
            const u32 row = g.ents_.by_slot(slot);
            if (n > 0 && row < g.players_.size()) g.tell_menu(row);  // containerMenu.broadcastChanges
            total += n;
            if (n != 0 && ++counted == 1) only = g.display_name(row);
        }
        if (work && work->spent) return item_spent(in);
        const Text none = where.text.empty() ? tr("commands.item.target.no_such_slot.unnamed")
                                             : tr("commands.item.target.no_such_slot").arg(where.text);
        // (The stack itself and not what it is called: as an argument of a text it is ItemStack.toString.)
        const Text failed = known ? tr("commands.item.target.failed.known_item")
                                        .arg(std::to_string(given.count()) + " " + std::string(world::item_name(given.item())))
                                  : tr("commands.item.target.failed");
        // "commands.item.<entity|block>.<replace|modify>.success[...]", with the stack behind the rest where the line says it
        const auto said = [&](std::string key, auto&& args) {
            Text t = tr(key.insert(0, changes ? "modify.success" : "replace.success")
                            .insert(0, block ? "commands.item.block." : "commands.item.entity.") +
                        (known ? ".known_item" : ""));
            args(t);
            if (known) t.arg(item_display_name(given));
            return t;
        };
        if (block) {
            if (selected == 0) return in.fail(none);
            if (counted == 0) return in.fail(failed);
            in.success(said("", [&](Text& t) { t.arg(total).arg(pos.x).arg(pos.y).arg(pos.z); }));
            return total;
        }
        feedback(
            in, counted, said(".single", [&](Text& t) { t.arg(total).arg(std::move(only)); }),
            [&](u32 all) { return said(".multiple", [&](Text& t) { t.arg(all); }); }, &failed, selected, &none);
        return in.failed ? 0 : total;
    }

    static i32 kick(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const Text reason = in.has("reason") ? message_component(in, "reason") : tr("multiplayer.disconnect.kicked");
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            const Text who = g.display_name(pi);
            g.kick(pi, reason);
            in.success(tr("commands.kick.success").arg(who).arg(reason));
        }
        return static_cast<i32>(slots.size());
    }

    // ---- /gamemode <gamemode> [<target>], /defaultgamemode <gamemode>
    static Text mode_name(GameType mode) { return tr(std::string("gameMode.") + std::string(name_of(mode))); }
    // GameModeCommand.setGameMode + logGamemodeChange: nothing is said of a player who is in that mode.
    static bool set_mode(Invocation& in, u32 pi, GameType mode) {
        Game& g = in.game;
        if (!g.set_game_mode(pi, mode)) return false;
        if (g.player_of(in.source) == pi) {
            in.success(tr("commands.gamemode.success.self").arg(mode_name(mode)));
        } else {
            if (g.send_command_feedback_) g.system_message(pi, tr("gameMode.changed").arg(mode_name(mode)));
            in.success(tr("commands.gamemode.success.other").arg(g.display_name(pi)).arg(mode_name(mode)));
        }
        return true;
    }
    // ---- /attribute <target> <attribute> (get [<scale>] | base (set <value> | get [<scale>] | reset) |
    //      modifier (add <id> <value> (add_value|add_multiplied_base|add_multiplied_total) | remove <id> |
    //      value get <id> [<scale>]))
    // AttributeCommand. Its messages name the modifier, the attribute and the entity in an order of
    // each one's own: that of the lambdas behind its exception types, read from the jar.
    struct Attributed {
        u32 slot = 0, row = 0, a = 0;
    };
    static Text description(u32 a) { return tr(entity::attr::kInfo[a].description); }  // getAttributeDescription
    // getLivingEntity
    static bool living(Invocation& in, Attributed& t) {
        if (!entity(in, "target", t.slot)) return false;
        t.row = in.game.ents_.by_slot(t.slot);
        t.a = static_cast<u32>(in.integer("attribute"));
        if (in.game.ents_.attrs.living(t.slot)) return true;
        return in.fail(tr("commands.attribute.failed.entity").arg(in.game.display_name(t.row)));
    }
    // getEntityWithAttribute: one that has it - of its own, or as its type has it. Nothing is made.
    static bool with_attribute(Invocation& in, Attributed& t) {
        if (!living(in, t)) return false;
        if (in.game.ents_.attrs.has(t.slot, t.a)) return true;
        return in.fail(tr("commands.attribute.failed.no_attribute").arg(in.game.display_name(t.row)).arg(description(t.a)));
    }
    // getAttributeInstance: "getAttributes().getInstance(attribute)", which makes the instance -
    // whatever the command then comes to. (Whoever is told of attributes is told of this one.)
    static bool instance(Invocation& in, Attributed& t) {
        if (!with_attribute(in, t)) return false;
        const u32 a = t.a;
        in.game.change_attribute(t.row, a, [a](entity::Attributes& at, u32 slot) { at.touch(slot, a); });
        return true;
    }
    static i32 scaled(double value, double scale) {  // "(int) (result * scale)", as Java casts
        const double v = value * scale;
        return v != v ? 0 : v >= 2147483647.0 ? 2147483647 : v <= -2147483648.0 ? -2147483647 - 1 : static_cast<i32>(v);
    }
    // What this server would only half do (Game::attribute_refused), said before anything is changed.
    static bool refused(Invocation& in, const Attributed& t, double value) {
        std::string why;
        if (!attribute_refused(t.a, value, t.row < in.game.players_.size(), why)) return false;
        in.fail(Text::literal(why + " are not supported by this server yet"));
        return true;
    }
    static i32 attribute_get(Invocation& in) {
        Attributed t;
        if (!with_attribute(in, t)) return 0;
        const double result = in.game.ents_.attrs.value(t.slot, t.a);
        in.success(tr("commands.attribute.value.get.success").arg(description(t.a)).arg(in.game.display_name(t.row)).arg(result),
                   false);
        return scaled(result, in.number("scale", 1.0));
    }
    static i32 attribute_base_get(Invocation& in) {
        Attributed t;
        if (!with_attribute(in, t)) return 0;
        const double result = in.game.ents_.attrs.base(t.slot, t.a);
        in.success(
            tr("commands.attribute.base_value.get.success").arg(description(t.a)).arg(in.game.display_name(t.row)).arg(result),
            false);
        return scaled(result, in.number("scale", 1.0));
    }
    static i32 attribute_base_set(Invocation& in) {
        Attributed t;
        if (!instance(in, t)) return 0;
        const double value = in.number("value");
        if (refused(in, t, value)) return 0;
        const u32 a = t.a;
        in.game.change_attribute(t.row, a, [a, value](entity::Attributes& at, u32 slot) { at.set_base(slot, a, value); });
        in.success(
            tr("commands.attribute.base_value.set.success").arg(description(a)).arg(in.game.display_name(t.row)).arg(value),
            false);
        return 1;
    }
    // "if (!getAttributes().resetBaseValue(attribute)) throw ERROR_NO_SUCH_ATTRIBUTE": the base of
    // its type again, of an instance that exists - one that does not is not made.
    static i32 attribute_base_reset(Invocation& in) {
        Attributed t;
        if (!with_attribute(in, t)) return 0;
        const u32 a = t.a;
        in.game.change_attribute(t.row, a, [a](entity::Attributes& at, u32 slot) { at.reset_base(slot, a); });
        in.success(tr("commands.attribute.base_value.reset.success")
                       .arg(description(a))
                       .arg(in.game.display_name(t.row))
                       .arg(in.game.ents_.attrs.base(t.slot, a)),
                   false);
        return 1;
    }
    static i32 attribute_modifier_add(Invocation& in) {
        Game& g = in.game;
        Attributed t;
        if (!instance(in, t)) return 0;
        const std::string_view id = in.string("id");
        const double value = in.number("value");
        const i32 op = in.which("add_value|add_multiplied_base|add_multiplied_total");
        if (g.ents_.attrs.has_modifier(t.slot, t.a, id))
            return in.fail(tr("commands.attribute.failed.modifier_already_present")
                               .arg(id)
                               .arg(description(t.a))
                               .arg(g.display_name(t.row)));
        // A size of its own by a modifier is one all the same; and a packet of an entity's
        // modifiers has to fit a frame (Game::kMaxModifierBytes).
        if (t.a == entity::attr::kScale)
            return in.fail(Text::literal("Entities of another size are not supported by this server yet"));
        if (refused(in, t, 0.0)) return 0;
        if (g.ents_.attrs.weight(t.slot) + id.size() + 24 > kMaxModifierBytes)
            return in.fail(Text::literal("An entity cannot carry that many attribute modifiers on this server"));
        const u32 a = t.a;
        g.change_attribute(t.row, a, [&](entity::Attributes& at, u32 slot) {
            at.add_modifier(slot, a, entity::make_modifier(id, value, static_cast<u32>(op)), true);  // addPermanentModifier
        });
        in.success(tr("commands.attribute.modifier.add.success").arg(id).arg(description(a)).arg(g.display_name(t.row)), false);
        return 1;
    }
    static i32 attribute_modifier_remove(Invocation& in) {
        Game& g = in.game;
        Attributed t;
        if (!instance(in, t)) return 0;
        const std::string_view id = in.string("id");
        const u32 a = t.a;
        bool removed = false;
        g.change_attribute(t.row, a, [&](entity::Attributes& at, u32 slot) { removed = at.remove_modifier(slot, a, id); });
        if (!removed)
            return in.fail(tr("commands.attribute.failed.no_modifier").arg(description(a)).arg(g.display_name(t.row)).arg(id));
        in.success(tr("commands.attribute.modifier.remove.success").arg(id).arg(description(a)).arg(g.display_name(t.row)),
                   false);
        return 1;
    }
    static i32 attribute_modifier_value(Invocation& in) {
        Game& g = in.game;
        Attributed t;
        if (!with_attribute(in, t)) return 0;
        const std::string_view id = in.string("id");
        double result = 0;
        if (!g.ents_.attrs.modifier_value(t.slot, t.a, id, result))
            return in.fail(tr("commands.attribute.failed.no_modifier").arg(description(t.a)).arg(g.display_name(t.row)).arg(id));
        in.success(tr("commands.attribute.modifier.value.get.success")
                       .arg(id)
                       .arg(description(t.a))
                       .arg(g.display_name(t.row))
                       .arg(result),
                   false);
        return scaled(result, in.number("scale", 1.0));
    }

    // ---- /experience add <target> <amount> [points|levels]
    // ---- /experience set <target> <amount> [points|levels]
    // ---- /experience query <target> (points|levels)
    // ExperienceCommand. What is told is CommandResponseTracker's count of the players it worked
    // for: one of them by its name, more by their number - and none (points set beyond what the
    // level holds, for each of them) the one error it has.
    static i32 experience_add(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "target", slots)) return 0;
        const i32 amount = in.integer("amount");
        const bool levels = in.has("levels");
        Tracked t;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            if (levels)
                g.give_experience_levels(pi, amount);
            else
                g.give_experience_points(pi, amount);
            track(g, t, pi, true);
        }
        return experience_feedback(in, t, "add", levels, amount, nullptr);
    }
    static i32 experience_feedback(Invocation& in, const Tracked& t, const char* how, bool levels, i32 amount,
                                   const Text* failed) {
        const std::string k = std::string("commands.experience.") + how + (levels ? ".levels" : ".points");
        const auto told = [&](const char* which, auto&& whom) {
            Text message = tr(k + which);
            message.arg(amount);
            message.arg(whom);
            return message;
        };
        if (!in.heard()) return feedback(in, t.changed, {}, [](u32) { return Text(); }, failed);
        return feedback(
            in, t.changed, told(".success.single", t.only), [&](u32 all) { return told(".success.multiple", all); }, failed);
    }
    static i32 experience_set(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "target", slots)) return 0;
        const i32 amount = in.integer("amount");
        const bool levels = in.has("levels");
        Tracked t;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            // POINTS: "if (a >= p.getXpNeededForNextLevel()) return false" - no more than its level holds.
            if (!levels && amount >= xp_needed(g.players_[pi].xp.level)) continue;
            if (levels)
                g.set_experience_levels(pi, amount);
            else
                g.set_experience_points(pi, amount);
            track(g, t, pi, true);
        }
        const Text failed = tr("commands.experience.set.points.invalid");
        return experience_feedback(in, t, "set", levels, amount, &failed);
    }
    static i32 experience_query(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        u32 one;
        if (!one_player(in, "target", one)) return 0;  // EntityArgument.getPlayer
        slots.push_back(one);
        const u32 pi = g.ents_.by_slot(slots[0]);
        const bool levels = in.has("levels");
        const i32 result = levels ? g.players_[pi].xp.level : xp_points(g.players_[pi].xp);
        in.success(tr(levels ? "commands.experience.query.levels" : "commands.experience.query.points")
                       .arg(g.display_name(pi))
                       .arg(result),
                   false);
        return result;
    }

    // ---- /advancement (grant|revoke) <targets> only <advancement> [<criterion>]
    // ---- /advancement (grant|revoke) <targets> (from|until|through) <advancement>
    // ---- /advancement (grant|revoke) <targets> everything
    // AdvancementCommands. An advancement that changed counts for its player, and a player for whom any did is named, or counted,
    // by what is told (CommandResponseTracker, NON_ZERO); that none did for anybody is an error, which names the one target there
    // was or says how many (ANY).
    static i32 advancements(Invocation& in) {
        Game& g = in.game;
        if (UNLIKELY(!g.has_.advancements)) return in.fail(Text::literal(advancement::kSwitchedOff));
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const bool grant = in.has("grant");
        std::vector<u32> which;  // getAdvancements: who stands above it, from its parent up, itself, and who stands below
        u32 criterion = advancement::kNone;
        const cmd::Value* const named = in.value("advancement");  // (none: everything)
        const cmd::Value* const of_it = in.value("criterion");
        if (named) {
            const u32 a = advancement::find(named->text);  // ResourceArgument.getAdvancement
            if (a == advancement::kNone)                   // (it was there as the line was read)
                return in.fail(tr("argument.resource.not_found").arg(named->text).arg("minecraft:advancement"));
            if (of_it && (criterion = advancement::criterion(a, of_it->text)) == advancement::kNone)
                return in.fail(tr("commands.advancement.criterionNotFound").arg(advancement::name(a)).arg(of_it->text));
            const bool through = in.has("through");
            if (through || in.has("until"))
                for (u32 above = advancement::parent(a); above != advancement::kNone; above = advancement::parent(above))
                    which.push_back(above);
            which.push_back(a);
            if (through || in.has("from")) which.insert(which.end(), advancement::below(a).begin(), advancement::below(a).end());
        } else {
            which.assign(advancement::all().begin(), advancement::all().end());
        }
        Tracked t;
        i32 total = 0;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            i32 changed = 0;
            if (of_it) {
                changed = grant ? award(g, pi, criterion) : g.revoke_criterion(pi, criterion);
            } else {
                // Of everything that is granted at once nothing slides in at the corner of the screen ("showAdvancements" is
                // false of that alone): what was there to be told before is told first, as ever.
                const bool quiet = grant && !named;
                if (quiet) g.flush_advancements(pi, true);
                if (grant)
                    for (const u32 a : which) changed += grant_advancement(g, pi, a);
                else if (g.players_[pi].records.advancements.begun())  // (of who has met nothing none of 1866 is asked)
                    for (const u32 a : which) changed += revoke_advancement(g, pi, a);
                if (quiet) g.flush_advancements(pi, false);
            }
            total += changed;
            track(g, t, pi, changed != 0);
        }
        const bool one = which.size() == 1;
        const std::string key = std::string("commands.advancement.") + (grant ? "grant" : "revoke") +
                                (of_it ? ".criterion"
                                 : one ? ".one"
                                       : ".many");
        const auto told = [&](const char* how, auto&& whom) {
            Text message = tr(key + how);
            if (of_it) message.arg(of_it->text);
            if (one)
                message.arg(advancement::name(which[0]));
            else
                message.arg(static_cast<u32>(which.size()));
            message.arg(whom);
            return message;
        };
        Text only;
        const u32 targets = given(in, "targets", slots, &only);
        const Text failed = targets == 1 ? told(".to.one.failure", only) : told(".to.many.failure", targets);
        feedback(in, t.changed, told(".to.one.success", t.only), [&](u32 all) { return told(".to.many.success", all); }, &failed);
        return in.failed ? 0 : total;
    }
    // Action.GRANT.perform: "if (progress.isDone()) return false", then every criterion that is left - also those that it is done
    // without. Action.REVOKE.perform: "if (!progress.hasProgress()) return false", then every one that was met.
    static bool grant_advancement(Game& g, u32 pi, u32 a) {
        if (g.players_[pi].records.advancements.done(a)) return false;
        const advancement::Range r = advancement::criteria(a);
        for (u32 c = r.first; c < r.first + r.count; ++c) award(g, pi, c);
        return true;
    }
    // (What it gives is given there and then: it is announced ahead of what the line answers. A function that it gives comes
    // behind the line, in its run, so the row stays the player's. Of a line that is no part of a run Game::act gives it.)
    static bool award(Game& g, u32 pi, u32 criterion) {
        const bool before = std::exchange(g.rewards_follow_, true);
        const bool met = g.award_criterion(pi, criterion);
        g.rewards_follow_ = before;
        if (!met) return false;
        if (g.owes_rewards() && (g.run_->running || g.run_->begun)) g.give_owed_rewards();
        return true;
    }
    static bool revoke_advancement(Game& g, u32 pi, u32 a) {
        if (!g.players_[pi].records.advancements.begun(a)) return false;
        const advancement::Range r = advancement::criteria(a);
        for (u32 c = r.first; c < r.first + r.count; ++c) g.revoke_criterion(pi, c);
        return true;
    }

    static i32 gamemode(Invocation& in) {
        Game& g = in.game;
        const GameType mode = static_cast<GameType>(in.value("gamemode")->integer);
        std::vector<u32> slots;
        if (in.has("target")) {
            if (!players(in, "target", slots)) return 0;
        } else {
            u32 slot;
            if (!self(in, slot, true)) return 0;
            slots.push_back(slot);
        }
        i32 count = 0;
        for (const u32 slot : slots) count += set_mode(in, g.ents_.by_slot(slot), mode);
        return count;
    }
    // DefaultGameModeCommands.setMode: what a newcomer is from now on - and, where the mode is
    // forced, what everyone is (MinecraftServer.enforceGameTypeForPlayers; nothing is said to them).
    static i32 defaultgamemode(Invocation& in) {
        Game& g = in.game;
        const GameType mode = static_cast<GameType>(in.value("gamemode")->integer);
        g.default_mode_ = mode;
        g.tell_hub(Setting::kDefaultGameMode, static_cast<i64>(mode));
        i32 count = 0;
        if (g.s_.force_gamemode)
            for (u32 pi = 0; pi < g.players_.size(); ++pi) count += g.set_game_mode(pi, mode);
        in.success(tr("commands.defaultgamemode.success").arg(mode_name(mode)));
        return count;
    }

    // ---- /difficulty [peaceful|easy|normal|hard]
    static Text difficulty_name(Difficulty d) { return tr(std::string("options.difficulty.") + std::string(name_of(d))); }
    static i32 difficulty(Invocation& in) {
        Game& g = in.game;
        for (u8 i = 0; i < 4; ++i) {
            const Difficulty d = static_cast<Difficulty>(i);
            if (!in.has(name_of(d))) continue;
            if (g.difficulty_ == d) return in.fail(tr("commands.difficulty.failure").arg(difficulty_name(d)));
            g.set_difficulty(d);
            in.success(tr("commands.difficulty.success").arg(difficulty_name(d)));
            return 0;
        }
        in.success(tr("commands.difficulty.query").arg(difficulty_name(g.difficulty_)), false);
        return static_cast<i32>(g.difficulty_);
    }

    // ---- /gamerule <rule> [<value>]: a row of kGameRules (GameRuleCommand.setRule / queryRule)
    static i32 gamerule(Invocation& in) {
        const GameRuleRow& row = *static_cast<const GameRuleRow*>(in.user);
        const u32 rule = game_rule_of(row.setting);
        Game& g = in.game;
        const auto said = [&](i32 v) { return Text::literal(row.flag ? std::string(v ? "true" : "false") : std::to_string(v)); };
        const cmd::Value* value = in.value("value");
        if (!value) {
            const i32 now = g.game_rule(rule);
            in.success(tr("commands.gamerule.query").arg(Text::literal(row.name)).arg(said(now)), false);
            return now;
        }
        const i32 now = row.flag ? value->flag : in.integer("value");
        if (g.game_rule(rule) == now) return in.fail(tr("commands.gamerule.not_set").arg(Text::literal(row.name)).arg(said(now)));
        g.put_game_rule(rule, now);
        g.tell_hub(row.setting, now);
        in.success(tr("commands.gamerule.set").arg(Text::literal(row.name)).arg(said(now)));
        return now;
    }

    // ---- /recipe (give|take) <targets> (<recipe>|*)
    // RecipeCommand: what a player is given or loses of the recipes it can learn - one of them, or all. What is counted is the
    // displays that came into a book or went out of it (addRecipes, removeRecipes: "return recipesToAdd.size()"), and who had any
    // (CommandResponseTracker: NON_ZERO); nothing for anybody is the command's failure.
    static i32 recipe(Invocation& in) {
        Game& g = in.game;
        if (UNLIKELY(!g.has_.recipe_book)) return in.fail(Text::literal(kNoRecipeBook));
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        RecipeNumber one = kNoRecipe;
        std::span<const RecipeNumber> recipes = learnable_recipes();
        if (const cmd::Value* named = in.value("recipe")) {  // (the argument: the command is called so as well)
            // ResourceArgument.getLearnableRecipe: one that is special is none ("ERROR_UNKNOWN_RESOURCE.create(...)": no place)
            one = find_recipe(named->text);
            if (one == kNoRecipe || recipe_special(one))
                return in.fail(tr("argument.resource.not_found").arg(named->text).arg("minecraft:recipe"));
            recipes = {&one, 1};
        }
        const bool give = in.has("give");
        Tracked t;
        i32 total = 0;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            const i32 n = give ? g.award_recipes(pi, recipes) : g.reset_recipes(pi, recipes);
            total += n;
            track(g, t, pi, n != 0);
        }
        const std::string k = give ? "commands.recipe.give" : "commands.recipe.take";
        const Text failed = tr(k + ".failed");
        feedback(
            in, t.changed, tr(k + ".success.single").arg(total).arg(std::move(t.only)),
            [&](u32 all, i32 sum) { return tr(k + ".success.multiple").arg(sum).arg(all); }, &failed, total);
        return in.failed ? 0 : total;
    }

    // ---- /weather (clear|rain|thunder) [<duration>]
    // WeatherCommand: for so many ticks - or, unsaid, for as long as the cycle would draw for it
    // (a clear spell: the wait for rain). The sky follows a hundredth a tick. What comes of the
    // command is the duration as it was given: -1 for none.
    static i32 weather_clear(Invocation& in) {
        const i32 duration = in.integer("duration", -1);
        in.game.set_weather(duration == -1 ? in.game.draw_weather(kRainDelay) : duration, 0, false, false);
        in.success(tr("commands.weather.set.clear"));
        return duration;
    }
    static i32 weather_rain(Invocation& in) {
        const i32 duration = in.integer("duration", -1);
        in.game.set_weather(0, duration == -1 ? in.game.draw_weather(kRainDuration) : duration, true, false);
        in.success(tr("commands.weather.set.rain"));
        return duration;
    }
    static i32 weather_thunder(Invocation& in) {
        const i32 duration = in.integer("duration", -1);
        in.game.set_weather(0, duration == -1 ? in.game.draw_weather(kThunderDuration) : duration, true, true);
        in.success(tr("commands.weather.set.thunder"));
        return duration;
    }

    // ---- /spawnpoint [<targets> [<pos> [<rotation>]]]
    // SetSpawnCommand: where the targets come back to from now on, whatever stands there (forced) -
    // the block the source is in, unless one is named; turned as the rotation says, or north... that
    // is, not at all (WorldCoordinates.ZERO_ROTATION). They are not told.
    static i32 spawnpoint(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (in.has("targets")) {
            if (!players(in, "targets", slots)) return 0;
        } else {
            slots.resize(1);
            if (!self(in, slots[0], true)) return 0;
        }
        BlockPos pos{floor_int(in.source.x), floor_int(in.source.y), floor_int(in.source.z)};
        if (in.value("pos") && !spawnable_pos(in, "pos", pos)) return 0;
        float yaw, pitch;
        spawn_rotation(in, "rotation", yaw, pitch);
        const Text first = g.display_name(g.ents_.by_slot(slots[0]));
        // "new RespawnConfig(RespawnData.of(source.getLevel().dimension(), ...))": the source's level, which is
        // not this game's when the line is run here for one of its players alone.
        const u32 dimension = in.source.dimension;
        for (const u32 slot : slots)
            if (const u32 row = g.ents_.by_slot(slot); row != kNone && row < g.players_.size())
                g.set_respawn_position(row, pos, yaw, pitch, true, false, dimension);
        const auto told = [&](const char* key) {
            Text t = tr(key);
            t.arg(pos.x).arg(pos.y).arg(pos.z).arg(yaw).arg(pitch).arg(kDimensions[dimension].name);
            return t;
        };
        Text single = told("commands.spawnpoint.success.single");
        single.arg(first);
        return feedback(in, static_cast<u32>(slots.size()), std::move(single), [&](u32 all) {
            Text t = told("commands.spawnpoint.success.multiple");
            t.arg(all);
            return t;
        });
    }

    // ---- /setworldspawn [<pos> [<rotation>]]
    // SetWorldSpawnCommand: the world's spawn is the block the source is in - asked of no bounds -
    // or the one named, turned as the rotation says or not at all; the server tells everyone
    // where it is another than it was (Game::set_world_spawn).
    static i32 setworldspawn(Invocation& in) {
        Game& g = in.game;
        BlockPos pos{floor_int(in.source.x), floor_int(in.source.y), floor_int(in.source.z)};
        if (in.value("pos") && !spawnable_pos(in, "pos", pos)) return 0;
        float yaw, pitch;
        spawn_rotation(in, "rotation", yaw, pitch);
        g.set_world_spawn(pos, yaw, pitch);
        in.success(tr("commands.setworldspawn.success").arg(pos.x).arg(pos.y).arg(pos.z).arg(yaw).arg(pitch).arg(g.dim_.name));
        return 1;
    }

    // ---- /op <targets>, /deop <targets>
    static i32 op(Invocation& in) { return Gate::op(in); }
    static i32 deop(Invocation& in) { return Gate::deop(in); }

    // ---- /ban <targets> [<reason>], /ban-ip <target> [<reason>] (server/commands/access.cpp, as the rest of who may come in)
    // "MessageArgument.getMessage(c, "reason")", of which "reason.getString()" is kept
    static i32 ban(Invocation& in) {
        if (!in.has("reason")) return Gate::ban(in, nullptr);
        const std::string reason = message_component(in, "reason").plain();
        return Gate::ban(in, &reason);
    }
    static i32 ban_ip(Invocation& in) {
        if (!in.has("reason")) return Gate::ban_ip(in, nullptr);
        const std::string reason = message_component(in, "reason").plain();
        return Gate::ban_ip(in, &reason);
    }

    // ---- /loot, /compute (server/commands/loot.cpp)
    static i32 loot(Invocation& in) { return Tables::loot(in); }
    static i32 compute(Invocation& in) { return Tables::compute(in); }

    // ---- /bossbar (server/commands/bossbar.cpp)
    static i32 bossbar(Invocation& in) { return in.game.run_bossbar(in); }
    // ---- /waypoint (server/commands/waypoint.cpp)
    static i32 waypoint_modify(Invocation& in) {
        u32 slot;
        return entity(in, "waypoint", slot) ? Locator::modify(in, slot) : 0;
    }

    // ---- /scoreboard, /trigger (server/commands/scoreboard.cpp)
    static i32 scoreboard(Invocation& in) { return Scores::scoreboard(in); }
    static i32 trigger(Invocation& in) {
        u32 slot;  // getPlayerOrException, before anything of the line is asked
        return self(in, slot, true) ? Scores::trigger(in, in.game.ents_.by_slot(slot)) : 0;
    }

    // ---- /title, /posteffect, /dialog, /particle (server/commands/shown.hpp)
    // CommandResponseTracker.sendFeedback, of what a line does to each of its targets.
    static i32 show(Invocation& in) {
        Game& g = in.game;
        std::vector<u32> slots;
        if (!players(in, "targets", slots)) return 0;
        const std::string_view command = in.steps[0].name;
        const Shown::Deed deed = command == "title"        ? Shown::title(in)
                                 : command == "posteffect" ? Shown::post_effect(in)
                                                           : Shown::dialog(in);
        u32 count = 0;
        Text first;
        for (const u32 slot : slots) {
            const u32 pi = g.ents_.by_slot(slot);
            const Shown::Did did = deed.each(pi);
            if (did == Shown::Did::kFailed) return 0;
            if (did == Shown::Did::kIt && count++ == 0) first = g.display_name(pi);
        }
        const Text failed = tr(deed.failed);
        return feedback(in, count, deed.single(std::move(first)), deed.multiple, deed.failed.empty() ? nullptr : &failed);
    }
    static i32 posteffect_list(Invocation& in) {
        u32 slot;
        return one_player(in, "target", slot) ? Shown::post_effects(in, in.game.ents_.by_slot(slot)) : 0;
    }
    static i32 particle(Invocation& in) {
        Game& g = in.game;
        double at[3] = {in.source.x, in.source.y, in.source.z},
               delta[3] = {0.0, 0.0, 0.0};  // "source.getPosition()", "Vec3.ZERO"
        if (const cmd::Value* pos = in.value("pos")) position(in, pos->coords, at);
        if (const cmd::Value* far = in.value("delta")) position(in, far->coords, delta);
        std::vector<u32> rows;
        if (const cmd::Value* viewers = in.value("viewers")) {
            // EntityArgument.getPlayers: some there are, in whichever level - and it is this one's whom anything is shown to.
            // (They are read, and the line is run once: Game::selectors_of.)
            std::vector<u32> slots;
            if (const cmd::NamedList* list = in.named_for(viewers->selector)) {
                if (list->all.empty()) return in.fail(tr("argument.entity.notfound.player"));
                here(in, *list, slots);
            } else if (!players(in, "viewers", slots)) {
                return 0;
            }
            for (const u32 slot : slots) rows.push_back(g.ents_.by_slot(slot));
        } else {  // "source.getServer().getPlayerList().getPlayers()"
            rows.resize(g.players_.size());
            for (u32 pi = 0; pi < rows.size(); ++pi) rows[pi] = pi;
        }
        return Shown::particle(in, at, delta, rows);
    }

    // ---- /tag, /enchant, /random, /spreadplayers, /fetchprofile, /stopwatch (server/commands/assorted.hpp)
    static i32 tallied(Invocation& in, Assorted::Tally& t) {
        if (!t.words) {  // (as feedback has it: that nothing was changed is a failure all the same)
            in.failed = t.count == 0;
            return static_cast<i32>(t.count);
        }
        const auto multiple = [&](u32 n) {
            Text all = t.words->multiple;
            all.fill(static_cast<i32>(n));
            return all;
        };
        return feedback(in, t.count, std::move(t.words->single), multiple, &t.words->failed);
    }
    static i32 tag(Invocation& in) {
        std::vector<u32> slots;
        Assorted::Tally t(in);
        if (!entities(in, "targets", slots)) return 0;
        return Assorted::change_tags(in, slots, t) ? tallied(in, t) : 0;
    }
    static i32 enchant(Invocation& in) {
        std::vector<u32> slots;
        Assorted::Tally t(in);
        if (!entities(in, "targets", slots)) return 0;
        return Assorted::enchant(in, slots, given(in, "targets", slots, nullptr), t) ? tallied(in, t) : 0;
    }
    static i32 random(Invocation& in) { return Assorted::random(in, source_name(in)); }
    static i32 fetchprofile(Invocation& in) {
        cmd::Named who;
        if (!in.has("entity")) return Assorted::fetch_profile(in);
        return entity_read(in, "entity", who) ? Assorted::fetch_profile_of(in, who) : 0;
    }

    // ---- /help [<command>]
    static i32 help(Invocation& in) {
        const std::string_view about = in.string("command");
        std::vector<std::string> lines;
        if (!in.game.commands_.usage(about, in.source.level, lines)) return in.fail(tr("commands.help.failed"));
        for (const std::string& line : lines) {
            std::string shown("/");
            if (!about.empty()) {
                shown += about;
                shown += ' ';
            }
            shown += line;
            in.success(Text::literal(shown), false);
        }
        return static_cast<i32>(lines.size());
    }
};

// What of these server/commands/loot.cpp uses.
bool Game::Tables::Arguments::entities(Invocation& in, std::string_view name, std::vector<u32>& slots) {
    return Commands::entities(in, name, slots);
}
bool Game::Tables::Arguments::players(Invocation& in, std::string_view name, std::vector<u32>& slots) {
    return Commands::players(in, name, slots);
}
bool Game::Tables::Arguments::entity(Invocation& in, std::string_view name, u32& row) {
    cmd::Named who;
    if (!Commands::entity_read(in, name, who)) return false;
    const u32 slot = Commands::slot_here(in, who);
    if (slot == kNone) return in.fail(Text::literal("Who is in another dimension is not asked for loot from here"));
    row = in.game.ents_.by_slot(slot);
    return true;
}
bool Game::Tables::Arguments::self(Invocation& in, u32& row) {
    u32 slot;
    if (!Commands::self(in, slot)) return false;
    row = in.game.ents_.by_slot(slot);
    return true;
}
bool Game::Tables::Arguments::loaded_pos(Invocation& in, std::string_view name, BlockPos& pos) {
    return Commands::loaded_block_pos(in, name, pos);
}
void Game::Tables::Arguments::position(const Invocation& in, std::string_view name, double (&out)[3]) {
    Commands::position(in, in.value(name)->coords, out);
}
bool Game::Tables::Arguments::container(Invocation& in, BlockPos pos) {
    return Commands::item_container(in, pos, "commands.item.target.not_a_container");
}
// CommandResponseTracker.sendFeedback(source, false, ...): of one that was tracked what `single` says, of more - or none - how
// many.
i32 Game::Tables::Arguments::say(Invocation& in, u32 n, Text single, std::string_view multiple, const std::string* table) {
    const auto many = [&](u32 all) {
        Text t = tr(multiple).arg(all);
        if (table) t.arg(*table);
        return t;
    };
    return Commands::feedback(in, n, std::move(single), many, nullptr, 0, nullptr, false);
}

// What a line that is run by several games - or by another than its level's - brings to all of them (KeptLine::brings_stacks).
// False: it said why not.
bool Game::line_stacks(cmd::Invocation& in, std::vector<u8>& out) {
    if (in.steps[0].name == "loot") return Tables::pack_drops(in, out);
    if (in.has("data") && in.steps[0].name == "data") return DataAccess::sources(in, &Commands::data_at, out);
    std::vector<ItemStack> stacks;
    if (!Commands::item_source(in, stacks)) return false;
    return Slots::pack(stacks, out) || in.fail(text::Text::literal(Commands::kTooMuchToBring));
}

// The commands in vanilla's own words: the nodes, their names and their order are those of
// the classes in net.minecraft.server.commands (tools/vanilla/command_probe.py compares the
// tree with reports/commands.json).
void Game::init_commands() {
    // (Every game has a tree of its own, which it may change, and begins with the same: its thousand lines are read once.)
    static const cmd::Registry all = [] {
        cmd::Registry r;
        r.expect(2000);
        fill_commands(r);
        return r;
    }();
    commands_ = all;
    commands_.names_of(&library_);
    commands_sent_ = commands_.version();
}

void Game::fill_commands(cmd::Registry& r) {
    using C = Commands;
    const std::string sources = "(" + std::string(kSoundSources) + ")";

    // AdvancementCommands
    for (const std::string advancement : {"advancement grant <targets:players> ", "advancement revoke <targets:players> "}) {
        r.add(advancement + "only <advancement:advancement> [<criterion:criterion>]", cmd::kGamemasters, &C::advancements);
        for (const std::string_view how : {"from", "until", "through"})
            r.add(advancement + std::string(how) + " <advancement:advancement>", cmd::kGamemasters, &C::advancements);
        r.add(advancement + "everything", cmd::kGamemasters, &C::advancements);
    }
    // AttributeCommand.
    const std::string attribute = "attribute <target:entity> <attribute:attribute> ";
    r.add(attribute + "get [<scale:double>]", cmd::kGamemasters, &C::attribute_get);
    r.add(attribute + "base set <value:double>", cmd::kGamemasters, &C::attribute_base_set);
    r.add(attribute + "base get [<scale:double>]", cmd::kGamemasters, &C::attribute_base_get);
    r.add(attribute + "base reset", cmd::kGamemasters, &C::attribute_base_reset);
    r.add(attribute + "modifier add <id:identifier> <value:double> (add_value|add_multiplied_base|add_multiplied_total)",
          cmd::kGamemasters, &C::attribute_modifier_add);
    r.add(attribute + "modifier remove <id:attribute_modifier>", cmd::kGamemasters, &C::attribute_modifier_remove);
    r.add(attribute + "modifier value get <id:attribute_modifier> [<scale:double>]", cmd::kGamemasters,
          &C::attribute_modifier_value);
    enter_execute(r);  // ExecuteCommand (server/commands/execute_tree.cpp)
    // BossBarCommands
    r.add("bossbar add <id:identifier> <name:component>", cmd::kGamemasters, &C::bossbar);
    r.add("bossbar remove <id:boss_bar>", cmd::kGamemasters, &C::bossbar);
    r.add("bossbar list", cmd::kGamemasters, &C::bossbar);
    for (const std::string_view what : {"name <name:component>", "color (pink|blue|red|green|yellow|purple|white)",
                                        "style (progress|notched_6|notched_10|notched_12|notched_20)", "value <value:int(0)>",
                                        "max <max:int(1)>", "visible <visible:bool>", "players [<targets:players>]"})
        r.add("bossbar set <id:boss_bar> " + std::string(what), cmd::kGamemasters, &C::bossbar);
    r.add("bossbar get <id:boss_bar> (value|max|visible|players)", cmd::kGamemasters, &C::bossbar);
    r.add("clear [<targets:players> [<item:item_predicate> [<maxCount:int(0)>]]]", cmd::kGamemasters, &C::clear);
    // CloneCommands: beginEndDestinationAndModeSuffix, destinationAndStrictSuffix, modeSuffix, wrapWithCloneMode
    for (const std::string from : {"", "from <sourceDimension:dimension> "})
        for (const std::string to : {"", "to <targetDimension:dimension> "})
            for (const std::string strict : {"", " strict"}) {
                const std::string rest = from + "<begin:block_pos> <end:block_pos> " + to + "<destination:block_pos>" + strict;
                r.add("clone " + rest, cmd::kGamemasters, &Land::clone);
                r.add("clone " + rest + " (replace|masked) [(force|move|normal)]", cmd::kGamemasters, &Land::clone);
                r.add("clone " + rest + " filtered <filter:block_predicate> [(force|move|normal)]", cmd::kGamemasters,
                      &Land::clone);
            }
    // ComputeCommand (LootContextSources.addContextSources)
    static constexpr struct {
        std::string_view of, in;  // what it is computed of, and what a provider there is checked in (minecraft:context_key_set)
    } kComputed[] = {{"default", "(command_compute_default)>"},
                     {"block <computePos:block_pos>", "(command_compute_position)>"},
                     {"entity <computeTarget:entity>", "(command_compute_entity)>"}};
    for (const auto& [of, in] : kComputed) {
        const std::string compute = "compute " + std::string(of) + " ", checked(in);
        r.add(compute + "float <provider:float_provider" + checked + " [<scale:float>]", cmd::kGamemasters, &C::compute);
        r.add(compute + "integer <provider:int_provider" + checked, cmd::kGamemasters, &C::compute);
    }
    {  // DataCommands: its three kinds in the order of ALL_PROVIDERS under each of its four words, and under `modify` what is
       // done (lambda$register$8) with what it is done with (decorateModification).
        const auto data = [&](const std::string& line) { r.add("data " + line, cmd::kGamemasters, &C::data); };
        const std::string_view kTargets[] = {"entity <target:entity>", "block <target:block_pos>", "storage <target:storage>"};
        const std::string_view kSources[] = {"entity <source:entity>", "block <source:block_pos>", "storage <source:storage>"};
        for (const std::string_view target : kTargets) {
            const std::string at(target);
            data("merge " + at + " <nbt:nbt_compound>");
            data("get " + at + " [<path:nbt_path> [<scale:double>]]");
            data("remove " + at + " <path:nbt_path>");
            for (const std::string_view how : {"insert <index:int>", "prepend", "append", "set", "merge"}) {
                const std::string does = "modify " + at + " <targetPath:nbt_path> " + std::string(how);
                for (const std::string_view source : kSources) {
                    data(does + " from " + std::string(source) + " [<sourcePath:nbt_path>]");
                    data(does + " string " + std::string(source) + " [<sourcePath:nbt_path> [<start:int> [<end:int>]]]");
                }
                for (const auto& [of, in] : kComputed) {
                    data(does + " compute " + std::string(of) + " float <provider:float_provider" + std::string(in));
                    data(does + " compute " + std::string(of) + " integer <provider:int_provider" + std::string(in));
                }
                data(does + " value <value:nbt_tag>");
            }
        }
    }
    // DamageCommand
    r.add("damage <target:entity> <amount:float(0)> [<damageType:damage_type>]", cmd::kGamemasters, &C::damage);
    r.add("damage <target:entity> <amount:float(0)> <damageType:damage_type> at <location:vec3>", cmd::kGamemasters, &C::damage);
    r.add("damage <target:entity> <amount:float(0)> <damageType:damage_type> by <entity:entity> [from <cause:entity>]",
          cmd::kGamemasters, &C::damage);
    // DataPackCommand
    for (const std::string_view where :
         {"", " after <existing:string=@packs_on>", " before <existing:string=@packs_on>", " last", " first"})
        r.add("datapack enable <name:string=@packs_off>" + std::string(where), cmd::kGamemasters, &Packs::enable);
    r.add("datapack disable <name:string=@packs_on>", cmd::kGamemasters, &Packs::disable);
    r.add("datapack list [(available|enabled)]", cmd::kGamemasters, &Packs::list);
    r.add("datapack @4create <id:string> <description:component>", cmd::kGamemasters, &Packs::create);
    r.add("debug start", cmd::kAdmins, &Profiling::debug_start);
    r.add("debug stop", cmd::kAdmins, &Profiling::debug_stop);
    r.end("debug @3function <name:function>", cmd::kAdmins, cmd::Stage::kTrace);  // (DebugCommand asks once more there)
    r.add("defaultgamemode <gamemode:gamemode>", cmd::kGamemasters, &C::defaultgamemode);
    r.add("dialog show <targets:players> <dialog:dialog>", cmd::kGamemasters, &C::show);
    r.add("dialog clear <targets:players>", cmd::kGamemasters, &C::show);
    r.add("difficulty", cmd::kGamemasters, &C::difficulty);
    r.add("difficulty peaceful", cmd::kGamemasters, &C::difficulty);
    r.add("difficulty easy", cmd::kGamemasters, &C::difficulty);
    r.add("difficulty normal", cmd::kGamemasters, &C::difficulty);
    r.add("difficulty hard", cmd::kGamemasters, &C::difficulty);
    r.add("effect clear [<targets:entities> [<effect:effect_or_tag>]]", cmd::kGamemasters, &C::effect_clear);
    r.add(
        "effect give <targets:entities> <effect:effect_or_tag> [<seconds:int(1,1000000)> [<amplifier:int(0,255)> "
        "[<hideParticles:bool>]]]",
        cmd::kGamemasters, &C::effect_give);
    r.add("effect give <targets:entities> <effect:effect_or_tag> infinite [<amplifier:int(0,255)> [<hideParticles:bool>]]",
          cmd::kGamemasters, &C::effect_give);
    r.add("me <action:message>", cmd::kAll, &C::me);
    r.add("enchant <targets:entities> <enchantment:enchantment> [<level:int(0)>]", cmd::kGamemasters, &C::enchant);
    r.add("experience add <target:players> <amount:int> [(points|levels)]", cmd::kGamemasters, &C::experience_add);
    r.add("experience set <target:players> <amount:int(0)> [(points|levels)]", cmd::kGamemasters, &C::experience_set);
    r.add("experience query <target:player> (points|levels)", cmd::kGamemasters, &C::experience_query);
    r.alias("xp", "experience", cmd::kGamemasters);
    r.add("fill <from:block_pos> <to:block_pos> <block:block_state> [(outline|hollow|destroy|strict)]", cmd::kGamemasters,
          &C::fill);
    r.add(
        "fill <from:block_pos> <to:block_pos> <block:block_state> replace [<filter:block_predicate> "
        "[(outline|hollow|destroy|strict)]]",
        cmd::kGamemasters, &C::fill);
    r.add("fill <from:block_pos> <to:block_pos> <block:block_state> keep", cmd::kGamemasters, &C::fill);
    r.add("fillbiome <from:block_pos> <to:block_pos> <biome:biome> [replace <filter:biome_or_tag>]", cmd::kGamemasters,
          &Land::fillbiome);
    r.add("forceload add <from:column_pos> [<to:column_pos>]", cmd::kGamemasters, &Land::forceload_add);
    r.add("forceload remove <from:column_pos> [<to:column_pos>]", cmd::kGamemasters, &Land::forceload_remove);
    r.add("forceload remove all", cmd::kGamemasters, &Land::forceload_remove_all);
    r.add("forceload query [<pos:column_pos>]", cmd::kGamemasters, &Land::forceload_query);
    enter_function(r);  // FunctionCommand
    r.add("gamemode <gamemode:gamemode> [<target:players>]", cmd::kGamemasters, &C::gamemode);
    // GameRuleCommand: a rule goes by its name, and by its name with the namespace. (In the order the client is sent vanilla's
    // rules in: the tree is compared.)
    for (const GameRuleRow& rule : kGameRules) {
        std::string value = " [<value:bool>]";
        if (!rule.flag) {
            value = " [<value:int(" + std::to_string(rule.least);
            if (rule.most != kAnyMost) value += "," + std::to_string(rule.most);
            value += ")>]";
        }
        for (const char* space : {"", "minecraft:"})
            r.add("gamerule " + std::string(space) + std::string(rule.name) + value, cmd::kGamemasters, &C::gamerule,
                  const_cast<GameRuleRow*>(&rule));
    }
    r.add("give <targets:players> <item:item> [<count:int(1)>]", cmd::kGamemasters, &C::give);
    r.add("help [<command:greedy>]", cmd::kAll, &C::help);
    // ItemCommands
    for (const std::string target : {"entity <target:entities> ", "block <target:block_pos> "}) {
        for (const std::string how : {"replace ", "fill ", "override "}) {
            for (const std::string source : {"entity <source:entities> ", "block <source:block_pos> "})
                r.add("item " + how + target + "<slots:slot_source> from " + source +
                          "<sourceSlots:slot_source> [<modifier:loot_modifier>]",
                      cmd::kGamemasters, &C::item);
            r.add("item " + how + target + "<slots:slot_source> with <item:item> [<count:int(1,99)>]", cmd::kGamemasters,
                  &C::item);
        }
        r.add("item modify " + target + "<slots:slot_source> <modifier:loot_modifier>", cmd::kGamemasters, &C::item);
    }
    r.add("kick <targets:players> [<reason:message>]", cmd::kAdmins, &C::kick);
    r.add("kill [<targets:entities>]", cmd::kGamemasters, &C::kill);
    r.add("list [uuids]", cmd::kAll, &C::list);
    // LocateCommand
    r.add("locate structure <structure:structure>", cmd::kGamemasters, &C::locate_structure);
    r.add("locate biome <biome:biome_or_tag>", cmd::kGamemasters, &C::locate_biome);
    r.add("locate poi <poi:poi_or_tag>", cmd::kGamemasters, &C::locate_poi);
    // LootCommand (addTargets: what stands behind a slot stands there again behind a count)
    for (const std::string_view to :
         {"replace entity <entities:entities> <slot:slot>", "replace entity <entities:entities> <slot:slot> <count:int(0)>",
          "replace block <targetPos:block_pos> <slot:slot>", "replace block <targetPos:block_pos> <slot:slot> <count:int(0)>",
          "insert <targetPos:block_pos>", "give <players:players>", "spawn <targetPos:vec3>"}) {
        const std::string loot = "loot " + std::string(to) + " ";
        for (const std::string_view with : {"[<tool:item>]", "mainhand", "offhand"})
            r.add(loot + "fish <loot_table:loot_table(fishing)> <pos:block_pos> " + std::string(with), cmd::kGamemasters,
                  &C::loot);
        r.add(loot + "loot <loot_table:loot_table>", cmd::kGamemasters, &C::loot);
        r.add(loot + "kill <target:entity>", cmd::kGamemasters, &C::loot);
        for (const std::string_view with : {"[<tool:item>]", "mainhand", "offhand"})
            r.add(loot + "mine <pos:block_pos> " + std::string(with), cmd::kGamemasters, &C::loot);
    }
    r.add("msg <targets:players> <message:message>", cmd::kAll, &C::msg);
    r.alias("tell", "msg", cmd::kAll);
    r.alias("w", "msg", cmd::kAll);
    r.add("swing [<targets:entities> [(mainhand|offhand) [<animation:swing_animation> [<duration:time(1)>]]]]", cmd::kGamemasters,
          &C::swing);
    r.add("particle <name:particle> [<pos:vec3>]", cmd::kGamemasters, &C::particle);
    r.add(
        "particle <name:particle> <pos:vec3> <delta:vec3_exact> <speed:float(0)> <count:int(0)> "
        "[(force|normal) [<viewers:players>]]",
        cmd::kGamemasters, &C::particle);
    r.add("place feature <feature:feature> [<pos:block_pos>]", cmd::kGamemasters, &Land::place_feature);
    r.add("place jigsaw <pool:template_pool> <target:identifier> <max_depth:int(1,20)> [<position:block_pos>]", cmd::kGamemasters,
          &Land::place_jigsaw);
    r.add("place structure <structure:structure_key> [<pos:block_pos>]", cmd::kGamemasters, &Land::place_structure);
    r.add(
        "place template <template:template> [<pos:block_pos> [<rotation:template_rotation> [<mirror:template_mirror> "
        "[<integrity:float(0,1)> [<seed:int> [strict]]]]]]",
        cmd::kGamemasters, &Land::place_template);
    r.add("playsound <sound:sound> [" + sources +
              " [<targets:players> [<pos:vec3> [<volume:float(0)> [<pitch:float(0,2)> "
              "[<minVolume:float(0,1)>]]]]]]",
          cmd::kGamemasters, &C::playsound);
    r.add("posteffect add <targets:players> <posteffect:post_effect>", cmd::kGamemasters, &C::show);
    r.add("posteffect clear <targets:players>", cmd::kGamemasters, &C::show);
    r.add("posteffect list <target:player>", cmd::kGamemasters, &C::posteffect_list);
    r.add("posteffect remove <targets:players> <posteffect:post_effect>", cmd::kGamemasters, &C::show);
    r.add("random value <range:int_range> [@2<sequence:identifier=@random_sequences>]", cmd::kAll, &C::random);
    r.add("random roll <range:int_range> [@2<sequence:identifier=@random_sequences>]", cmd::kAll, &C::random);
    {
        const std::string seeds = " [<seed:int> [<includeWorldSeed:bool> [<includeSequenceId:bool>]]]";
        r.add("random @2reset *" + seeds, cmd::kAll, &C::random);
        r.add("random reset <sequence:identifier=@random_sequences>" + seeds, cmd::kAll, &C::random);
    }
    r.add("reload", cmd::kGamemasters, &Packs::reload);
    for (const std::string_view how : {"give", "take"})
        for (const std::string_view what : {"<recipe:recipe>", "*"})
            r.add("recipe " + std::string(how) + " <targets:players> " + std::string(what), cmd::kGamemasters, &C::recipe);
    r.add("fetchprofile name <name:greedy>", cmd::kGamemasters, &C::fetchprofile);
    r.add("fetchprofile id <id:uuid>", cmd::kGamemasters, &C::fetchprofile);
    r.add("fetchprofile entity <entity:entity>", cmd::kGamemasters, &C::fetchprofile);
    enter_return(r);  // ReturnCommand
    r.add("ride <target:entity> mount <vehicle:entity>", cmd::kGamemasters, &C::ride_mount);
    r.add("ride <target:entity> dismount", cmd::kGamemasters, &C::ride_dismount);
    r.add("rotate <target:entity> <rotation:rotation>", cmd::kGamemasters, &C::rotate);
    r.add("rotate <target:entity> facing entity <facingEntity:entity> [<facingAnchor:anchor>]", cmd::kGamemasters, &C::rotate);
    r.add("rotate <target:entity> facing <facingLocation:vec3>", cmd::kGamemasters, &C::rotate);
    r.add("say <message:message>", cmd::kGamemasters, &C::say);
    // ScheduleCommand
    r.add("schedule function <function:function> <time:time> [(append|replace)]", cmd::kGamemasters, &Packs::schedule);
    r.add("schedule clear <function:identifier=@@scheduled>", cmd::kGamemasters, &Packs::schedule_clear);
    {  // ScoreboardCommand: addNumberFormats' three, and its own end, stand under two of them
        const auto board = [&](const std::string& line) { r.add("scoreboard " + line, cmd::kGamemasters, &C::scoreboard); };
        const auto formats = [&](const std::string& line) {
            for (const char* format : {" blank", " fixed <contents:component>", " styled <style:style>", ""})
                board(line + format);
        };
        board("objectives list");
        board("objectives add <objective:word> <criteria:criteria> [<displayName:component>]");
        board("objectives modify <objective:objective> displayname <displayName:component>");
        board("objectives modify <objective:objective> rendertype (integer|hearts)");
        board("objectives modify <objective:objective> displayautoupdate <value:bool>");
        formats("objectives modify <objective:objective> numberformat");
        board("objectives remove <objective:objective>");
        board("objectives setdisplay <slot:display_slot> [<objective:objective>]");
        board("players list [<target:score_holder>]");
        board("players set <targets:score_holders> <objective:objective> <score:int>");
        board("players get <target:score_holder> <objective:objective>");
        board("players add <targets:score_holders> <objective:objective> <score:int(0)>");
        board("players remove <targets:score_holders> <objective:objective> <score:int(0)>");
        board("players reset <targets:score_holders> [<objective:objective>]");
        board("players enable <targets:score_holders> <objective:trigger_objective>");
        board("players display name <targets:score_holders> <objective:objective> [<name:component>]");
        formats("players display numberformat <targets:score_holders> <objective:objective>");
        board(
            "players operation <targets:score_holders> <targetObjective:objective> <operation:operation> <source:score_holders> "
            "<sourceObjective:objective>");
    }
    r.add("seed", cmd::kGamemasters, &C::seed);        // (a dedicated server's: on a client's own world anyone may ask)
    r.add("version", cmd::kGamemasters, &C::version);  // (...as of this one)
    r.add("setblock <pos:block_pos> <block:block_state> [(destroy|keep|replace|strict)]", cmd::kGamemasters, &C::setblock);
    r.add("spawnpoint [<targets:players> [<pos:block_pos> [<rotation:rotation>]]]", cmd::kGamemasters, &C::spawnpoint);
    r.add("setworldspawn [<pos:block_pos> [<rotation:rotation>]]", cmd::kGamemasters, &C::setworldspawn);
    r.add("spectate [<target:entity> [<player:player>]]", cmd::kGamemasters, &C::spectate);
    {
        const std::string spread = "spreadplayers <center:vec2> <spreadDistance:float(0)> <maxRange:float(1)> ";
        r.add(spread + "<respectTeams:bool> <targets:entities>", cmd::kGamemasters, &Assorted::spread);
        r.add(spread + "under <maxHeight:int> <respectTeams:bool> <targets:entities>", cmd::kGamemasters, &Assorted::spread);
    }
    r.add("stopsound <targets:players> [* <sound:sound>]", cmd::kGamemasters, &C::stopsound);
    r.add("stopsound <targets:players> " + sources + " [<sound:sound>]", cmd::kGamemasters, &C::stopsound);
    r.add("stopwatch create <id:identifier>", cmd::kGamemasters, &Assorted::stopwatch);
    r.add("stopwatch query <id:stopwatch> [<scale:double>]", cmd::kGamemasters, &Assorted::stopwatch);
    r.add("stopwatch restart <id:stopwatch>", cmd::kGamemasters, &Assorted::stopwatch);
    r.add("stopwatch remove <id:stopwatch>", cmd::kGamemasters, &Assorted::stopwatch);
    r.add("summon <entity:summonable> [<pos:vec3> [<nbt:nbt_compound>]]", cmd::kGamemasters, &C::summon);
    // TeamCommand (each of its subcommands under the name of `team`, in that class's order)
    r.add("tag <targets:entities> add <name:word>", cmd::kGamemasters, &C::tag);
    r.add("tag <targets:entities> remove <name:word=@tags>", cmd::kGamemasters, &C::tag);
    r.add("tag <targets:entities> list", cmd::kGamemasters, &Assorted::list_tags);
    for (const std::string_view what :
         {"list [<team:team>]", "add <team:word> [<displayName:component>]", "remove <team:team>", "empty <team:team>",
          "join <team:team> [<members:score_holders>]", "leave <members:score_holders>",
          "modify <team:team> displayName <displayName:component>", "modify <team:team> color reset",
          "modify <team:team> color <value:team_color>", "modify <team:team> friendlyFire <allowed:bool>",
          "modify <team:team> seeFriendlyInvisibles <allowed:bool>",
          "modify <team:team> nametagVisibility (never|hideForOtherTeams|hideForOwnTeam|always)",
          "modify <team:team> deathMessageVisibility (never|hideForOtherTeams|hideForOwnTeam|always)",
          "modify <team:team> collisionRule (never|pushOwnTeam|pushOtherTeams|always)",
          "modify <team:team> prefix <prefix:component>", "modify <team:team> suffix <suffix:component>"})
        r.add("team " + std::string(what), cmd::kGamemasters, &C::team);
    r.add("teammsg <message:message>", cmd::kAll, &C::teammsg);
    r.alias("tm", "teammsg", cmd::kAll);
    r.add("teleport <location:vec3>", cmd::kGamemasters, &C::teleport_cmd);
    r.add("teleport <destination:entity>", cmd::kGamemasters, &C::teleport_cmd);
    r.add("teleport <targets:entities> <location:vec3> [<rotation:rotation>]", cmd::kGamemasters, &C::teleport_cmd);
    r.add("teleport <targets:entities> <location:vec3> facing entity <facingEntity:entity> [<facingAnchor:anchor>]",
          cmd::kGamemasters, &C::teleport_cmd);
    r.add("teleport <targets:entities> <location:vec3> facing <facingLocation:vec3>", cmd::kGamemasters, &C::teleport_cmd);
    r.add("teleport <targets:entities> <destination:entity>", cmd::kGamemasters, &C::teleport_cmd);
    r.alias("tp", "teleport", cmd::kGamemasters);
    r.add("tellraw <targets:players> <message:component>", cmd::kGamemasters, &C::tellraw);
    Testing::enter(r);  // TestCommand
    // TickCommand: what it suggests for a rate and a time is its own (`.suggests`), not the types'.
    r.add("tick query", cmd::kAdmins, &C::tick_query);
    r.add("tick rate <rate:float(1,10000)=20>", cmd::kAdmins, &C::tick_rate);
    r.add("tick step", cmd::kAdmins, &C::tick_step);
    r.add("tick step stop", cmd::kAdmins, &C::tick_step_stop);
    r.add("tick step <time:time(1)=1t|1s>", cmd::kAdmins, &C::tick_step);
    r.add("tick sprint stop", cmd::kAdmins, &C::tick_sprint_stop);
    r.add("tick sprint <time:time(1)=60s|1d|3d>", cmd::kAdmins, &C::tick_sprint);
    r.add("tick unfreeze", cmd::kAdmins, &C::tick_freeze);
    r.add("tick freeze", cmd::kAdmins, &C::tick_freeze);
    // TimeCommand: the same nodes under "time" and under "time of <clock>" (addClockNodes), in
    // that order; "query gametime" is the level's and stands under the first alone.
    for (const std::string& at : {std::string("time"), std::string("time of <clock:clock>")}) {
        r.add(at + " set <time:time>", cmd::kGamemasters, &C::time_set);
        r.add(at + " set <timemarker:time_marker>", cmd::kGamemasters, &C::time_marker);
        r.add(at + " add <time:time(-2147483648)>", cmd::kGamemasters, &C::time_add);
        r.add(at + " pause", cmd::kGamemasters, &C::time_pause);
        r.add(at + " resume", cmd::kGamemasters, &C::time_pause);
        r.add(at + " rate <rate:float(0.00001,1000)>", cmd::kGamemasters, &C::time_rate);
        r.add(at + " query time", cmd::kGamemasters, &C::time_query);
        r.add(at + " query <timeline:timeline> [repetition]", cmd::kGamemasters, &C::time_query_timeline);
        if (at == "time") r.add("time query gametime", cmd::kGamemasters, &C::time_query_gametime);
    }
    r.add("title <targets:players> clear", cmd::kGamemasters, &C::show);
    r.add("title <targets:players> reset", cmd::kGamemasters, &C::show);
    for (const char* line : {"title", "subtitle", "actionbar"})
        r.add("title <targets:players> " + std::string(line) + " <title:component>", cmd::kGamemasters, &C::show);
    r.add("title <targets:players> times <fadeIn:time(0)> <stay:time(0)> <fadeOut:time(0)>", cmd::kGamemasters, &C::show);
    r.add("trigger <objective:trigger_objective>", cmd::kAll, &C::trigger);
    r.add("trigger <objective:trigger_objective> (add|set) <value:int>", cmd::kAll, &C::trigger);
    // WaypointCommand
    r.add("waypoint list", cmd::kGamemasters, &Locator::list);
    for (const std::string_view what : {"color <color:team_color>", "color hex <color:hex_color>", "color reset", "style reset",
                                        "style set <style:identifier>"})
        r.add("waypoint modify <waypoint:entity> " + std::string(what), cmd::kGamemasters, &C::waypoint_modify);
    r.add("weather clear [<duration:time(1)>]", cmd::kGamemasters, &C::weather_clear);
    r.add("weather rain [<duration:time(1)>]", cmd::kGamemasters, &C::weather_rain);
    r.add("weather thunder [<duration:time(1)>]", cmd::kGamemasters, &C::weather_thunder);
    r.add("worldborder add <distance:double(-59999968,59999968)> [<time:time(0)>]", cmd::kGamemasters, &Borders::add);
    r.add("worldborder set <distance:double(-59999968,59999968)> [<time:time(0)>]", cmd::kGamemasters, &Borders::set);
    r.add("worldborder center <pos:vec2>", cmd::kGamemasters, &Borders::center);
    r.add("worldborder damage amount <damagePerBlock:float(0)>", cmd::kGamemasters, &Borders::damage_amount);
    r.add("worldborder damage buffer <distance:float(0)>", cmd::kGamemasters, &Borders::damage_buffer);
    r.add("worldborder get", cmd::kGamemasters, &Borders::get);
    r.add("worldborder warning distance <distance:int(0)>", cmd::kGamemasters, &Borders::warning_distance);
    r.add("worldborder warning time <time:time(0)>", cmd::kGamemasters, &Borders::warning_time);
    r.add("ban-ip <target:word> [<reason:message>]", cmd::kAdmins, &C::ban_ip);
    r.add("banlist", cmd::kAdmins, &Gate::banlist);
    r.add("banlist ips", cmd::kAdmins, &Gate::banlist);
    r.add("banlist players", cmd::kAdmins, &Gate::banlist);
    r.add("ban <targets:profile> [<reason:message>]", cmd::kAdmins, &C::ban);
    r.add("deop <targets:profile=@operators>", cmd::kAdmins, &C::deop);
    r.add("op <targets:profile=@no_operators>", cmd::kAdmins, &C::op);
    r.add("pardon <targets:profile=@banned>", cmd::kAdmins, &Gate::pardon);
    r.add("pardon-ip <target:word=@banned_addresses>", cmd::kAdmins, &Gate::pardon_ip);
    r.add("perf start", cmd::kOwners, &Profiling::perf_start);
    r.add("perf stop", cmd::kOwners, &Profiling::perf_stop);
    r.add("save-all [flush]", cmd::kOwners, &Land::save_all);
    r.add("save-off", cmd::kOwners, &Land::save_off);
    r.add("save-on", cmd::kOwners, &Land::save_on);
    r.add("setidletimeout <minutes:int(0)>", cmd::kAdmins, &C::setidletimeout);
    r.add("stop", cmd::kOwners, &C::stop);
    r.add("transfer <hostname:string> [<port:int(1,65535)> [<players:players>]]", cmd::kAdmins, &C::transfer);
    r.add("whitelist on", cmd::kAdmins, &Gate::whitelist_on);
    r.add("whitelist off", cmd::kAdmins, &Gate::whitelist_off);
    r.add("whitelist list", cmd::kAdmins, &Gate::whitelist_list);
    r.add("whitelist add <targets:profile=@not_whitelisted>", cmd::kAdmins, &Gate::whitelist_add);
    r.add("whitelist remove <targets:profile=@whitelisted>", cmd::kAdmins, &Gate::whitelist_remove);
    r.add("whitelist reload", cmd::kAdmins, &Gate::whitelist_reload);
}

}  // namespace server
