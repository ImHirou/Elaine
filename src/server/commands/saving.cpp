// SPDX-License-Identifier: GPL-3.0-or-later
// /save-all, /save-off, /save-on: SaveAllCommand, SaveOffCommand, SaveOnCommand (26.3), and what they set off - which is
// MinecraftServer.saveEverything and setAutoSave.
//
// What there is to save lies with four threads: the chunks and the files of each dimension with its game, the players' files,
// world.json and the scoreboard with the hub. So the line asks the hub, the hub every game, each does its own part in one loop of
// its own - the chunks that differ from the disk, as one picture of its dimension -, and what vanilla says when it has done all
// of it is said when the last of them has: some loops after the line was typed, and no game has stood still for a disk. With
// `flush` that is when all of it is on the disk - by then, and not later, may somebody copy the world's directory.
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
    in.success(tr("commands.save.saving"), false);
    const SaveWord ask{++g.saves_.ids, static_cast<u8>(g.owner_), static_cast<u8>(in.has("flush")), 1};
    g.saves_.asked.push_back({ask.id, in.source});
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

// Once a loop, ahead of tend_chunks - which writes, before this loop is over, every chunk that is marked for it (kSaveNow).
void Game::begin_saves() {
    for (const SaveWord& word : saves_.waiting) saves_.running.push_back(word);
    saves_.waiting.clear();
    if (keeps_players())
        for (u32 pi = 0; pi < players_.size(); ++pi) {
            if (vehicle_let_go(pi))
                mail_player(pi);
            else
                saves_.players.push_back(players_[pi].uuid);  // (what it rode is in no chunk's bytes yet: tend_saves)
        }
    save_time();
    saves_.chunks.clear();
    if (world_.persistent())
        world_.for_each([&](world::Chunk& c) {
            c.saved_tick = world::Chunk::kSaveNow;
            save_now_ = true;
            saves_.chunks.push_back({c.x, c.z});
        });
}

// ...and behind it: is what was asked for done? (The chunks are looked at from the last to the first, each until it is written:
// one question a loop while the disk is at work.)
void Game::tend_saves() {
    if (save_now_) return;  // (one waits for another: may_be_written)
    std::erase_if(saves_.players, [&](const Uuid& id) {
        const u32 row = ents_.find(id);
        if (row == kNone || row >= players_.size()) return true;  // (it left, and its file was written as it did)
        if (!vehicle_let_go(row)) return false;
        mail_player(row);
        return true;
    });
    if (!saves_.players.empty()) return;
    const bool failed = world_.store().failed();
    while (!saves_.chunks.empty() && world_.store().written(saves_.chunks.back().first, saves_.chunks.back().second))
        saves_.chunks.pop_back();
    const bool on_disk = saves_.chunks.empty() && !poi_.writing() && files_.busy() == 0;
    std::erase_if(saves_.running, [&](SaveWord word) {
        if (word.flush && !on_disk) return false;
        word.ok = !(word.flush && failed);
        box_.send_as(kHub, MailKind::kSavedAll, word);
        return true;
    });
}

}  // namespace server
