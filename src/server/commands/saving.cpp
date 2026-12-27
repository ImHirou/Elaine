// SPDX-License-Identifier: GPL-3.0-or-later
// /save-all, /save-off, /save-on: SaveAllCommand, SaveOffCommand, SaveOnCommand (26.3), and what they set off - which is
// MinecraftServer.saveEverything and setAutoSave.
//
// What there is to save lies with four threads: the chunks and the files of each dimension with its game, the players' files,
// world.json and the scoreboard with the hub. So the line asks the hub, the hub every game, each does its own part in one loop of
// its own - the chunks that differ from the disk, as one picture of its dimension -, and what vanilla says when it has done all
// of it is said when the last of them has: some loops after the line was typed, and no game has stood still for a disk. With
// `flush` that is when all of it is on the disk, synced: what is loaded, what has left and waited for others of its region, what
// was on its way, the hub's files - by then, and not later, may somebody copy the world's directory. What cannot be written is
// said to be so at once ("Unable to save the game"), for the save it is of and no later one.
//
// `/save-off`: the chunks are written no more as their turns come, nor the files beside them, and none leaves the world ("if
// (!level.noSave) this.processUnloads(haveTime)") - it stays in memory until there is a turn again. `/save-all` writes them all
// the same ("force"), and so does the server when it stops. Players' files are written as ever, world.json with them.
#include <algorithm>

#include "server/commands/land.hpp"
#include "text/text.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

}  // namespace

// SaveAllCommand.saveAll
i32 Game::Land::save_all(Invocation& in) {
    Game& g = in.game;
    // (elaine.json: saving.world. "Saved the game" would be what somebody goes by who then turns the server off.)
    if (!g.keeps_world()) return in.fail(Text::literal("This server does not write its world"));
    in.success(tr("commands.save.saving"), false);
    const SaveWord ask{++g.saves_.ids, static_cast<u8>(g.owner_), static_cast<u8>(in.has("flush")), 1};
    g.saves_.asked.push_back({ask.id, g.for_later(in.source, true)});
    g.box_.send_as(kHub, MailKind::kSaveAll, ask);
    return 1;
}

i32 Game::Land::save_off(Invocation& in) {
    if (!in.game.autosave_) return in.fail(tr("commands.save.alreadyOff"));
    in.game.autosave_ = false;
    in.game.tell_hub(Setting::kAutosave, 0);
    in.success(tr("commands.save.disabled"));
    return 1;
}

i32 Game::Land::save_on(Invocation& in) {
    if (in.game.autosave_) return in.fail(tr("commands.save.alreadyOn"));
    in.game.autosave_ = true;
    in.game.tell_hub(Setting::kAutosave, 1);
    in.success(tr("commands.save.enabled"));
    return 1;
}

// ---------------------------------------------------------------------------- a game's part

// The hub's word: all that is this game's is to go to the disk (MailKind::kSaveAll) - or, to the game that asked, that it has
// (kSavedAll).
void Game::hear_save(MailKind kind, const SaveWord& word) {
    if (kind == MailKind::kSaveAll) {
        saves_.waiting.push_back(word);
        return;
    }
    const auto at =
        std::find_if(saves_.asked.begin(), saves_.asked.end(), [&](const Saves::Asked& a) { return a.id == word.id; });
    if (at == saves_.asked.end()) return;
    const cmd::Source source = std::move(at->source);
    saves_.asked.erase(at);
    if (word.ok)
        command_success(source, tr("commands.save.success"), true);
    else
        command_failure(source, tr("commands.save.failed"));
}

// Once a loop, ahead of tend_chunks - which writes, before this loop is over, every chunk that is marked for it (kSaveNow). The
// words that have come by now are one save.
void Game::begin_saves() {
    Saves::One& save = saves_.running.emplace_back();
    save.words.swap(saves_.waiting);
    save.flush = std::ranges::any_of(save.words, [](const SaveWord& w) { return w.flush != 0; });
    save.failures = saves_failed();
    if (save.flush) files_.sync_all(true);
    files_.retry();  // (what could not be written before)
    if (keeps_players())
        for (u32 pi = 0; pi < players_.size(); ++pi) {
            if (vehicle_let_go(pi))
                mail_player(pi);
            else
                save.players.push_back(players_[pi].uuid);  // (what it rode is in no chunk's bytes yet: tend_save)
        }
    save_time();
    if (!keeps_world()) return;
    world_.for_each([&](world::Chunk& c) {
        c.saved_tick = world::Chunk::kSaveNow;
        save_now_ = true;
    });
}

// ...and behind it: is what was asked for done? Each save by itself; what they have in common is written once.
void Game::tend_saves() {
    std::erase_if(saves_.running, [&](Saves::One& save) { return tend_save(save); });
    if (saves_.running.empty()) files_.sync_all(false);
}

bool Game::tend_save(Saves::One& save) {
    const auto answer = [&](bool ok, bool flushes) {
        std::erase_if(save.words, [&](SaveWord word) {
            if (word.flush && !flushes) return false;
            word.ok = ok;
            box_.send_as(kHub, MailKind::kSavedAll, word);
            return true;
        });
        return save.words.empty();
    };
    // What went wrong is said at once, and once: whoever waits for the disk would wait until there is room again. (It is all
    // kept, and tried again: by itself, or with the next line.)
    if (UNLIKELY(saves_failed() != save.failures)) return answer(false, true);
    if (!save.handed) {
        if (save_now_) return false;  // (one chunk waits for another: may_be_written)
        std::erase_if(save.players, [&](const Uuid& id) {
            const u32 row = ents_.find(id);
            if (row == kNone || row >= players_.size()) return true;  // (it left, and its file was written as it did)
            if (!vehicle_let_go(row)) return false;
            mail_player(row);
            return true;
        });
        if (!save.players.empty()) return false;
        if (poi_.writing()) return false;  // (so many chunks a tick: save_poi)
        if (!save.poi) {
            save.poi = true;
            save_poi();  // (...and what has changed since the file that was on its way was begun)
            if (poi_.writing()) return false;
        }
        save.handed = true;
        save.files = files_.written();
        // ChunkMap.saveAllChunks: "this.processUnloads(() -> true); this.synchronize(true).join()" - those that have left are
        // waiting for others of their region, and go with these.
        if (save.flush && world_.persistent()) save.chunks = world_.store().flush();
        if (answer(true, false)) return true;
    }
    if (world_.persistent() && !world_.store().flushed(save.chunks)) return false;
    return files_.settled(save.files) && answer(true, true);
}

// The server stops, and with that everything is saved (save_world): who waits for less is told so while it can be.
void Game::stop_saves() {
    for (const Saves::Asked& a : saves_.asked)
        command_failure(a.source, Text::literal("The server stops: the game is saved as it does"));
    saves_ = {};
}

}  // namespace server
