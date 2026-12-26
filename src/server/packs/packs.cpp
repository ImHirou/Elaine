// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/packs.hpp"

#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "proto/frame.hpp"
#include "proto/static_data.hpp"
#include "server/packs/functions.hpp"
#include "server/packs/timers.hpp"

namespace server {

using text::Text;

namespace {

constexpr std::string_view kTickTag = "minecraft:tick", kLoadTag = "minecraft:load";

std::vector<std::string> ids_of(const packs::Library& library, std::string_view tag) {
    std::vector<std::string> out;
    if (const packs::FunctionTag* const t = library.function_tag(tag))
        for (const u32 f : t->functions) out.push_back(library.functions[f].id);
    return out;
}

// Whoever types: a player, or the console - which is neither a command block nor what runs the functions of a pack.
bool same_source(const cmd::Source& a, const cmd::Source& b) {
    return a.player == cmd::kNone ? b.player == cmd::kNone && a.block == b.block && a.silent == b.silent : a.entity == b.entity;
}

}  // namespace

// ---------------------------------------------------------------------------- what the loop calls

void Game::Packs::begin(Game& g) {
    g.packs_ = std::make_unique<Packs>();
    Packs& p = *g.packs_;
    p.repository = g.info_.packs.repository ? g.info_.packs.repository : std::make_shared<const packs::Repository>();
    if (g.info_.packs.library) g.library_ = g.info_.packs.library;
    took(g);
}

// ServerFunctionManager.replaceLibrary: "postReload(library)".
void Game::Packs::took(Game& g) {
    if (g.dimension_ != kOverworldDimension) return;
    Packs& p = *g.packs_;
    p.loading = ids_of(*g.library_, kLoadTag);
    p.ticking = ids_of(*g.library_, kTickTag);
    p.post_reload = true;
    g.functions_tick_ = !p.loading.empty() || !p.ticking.empty();
}

void Game::Packs::hear(Game& g, const PackWord& word) {
    Packs& p = *g.packs_;
    if (word.repository) p.repository = word.repository;
    if (word.library) {
        g.library_ = word.library;
        const PackTaken taken{word.library->version};
        g.box_.send_as(kHub, MailKind::kPacks, taken);
        tell_players(g);
        took(g);
    }
    if (word.answers == 0) return;
    const auto at = std::find_if(p.asked.begin(), p.asked.end(), [&](const Asked& a) { return a.id == word.answers; });
    if (at == p.asked.end()) return;
    const Asked asked = std::move(*at);
    p.asked.erase(at);
    answer(g, asked, word);
}

// PlayerList.reloadResources: every client is told anew what it was told as it joined - its advancements, whole (they come with
// the player's next tick), the tags, what its screens ask about recipes, its recipe book. (saveAll ahead of it is left out:
// nothing of a player is read again from its file.)
void Game::Packs::tell_players(Game& g) {
    if (g.players_.empty()) return;
    // ClientboundUpdateTagsPacket: the same body as in the configuration state, under this state's number.
    const std::span<const u8> tags = proto::tags_body();
    proto::Reader r(tags.data(), tags.size());
    r.varint();
    base::ByteBuf body(tags.size() + 8), frame;
    body.commit(proto::put_varint(body.reserve(5), proto::ids::play::cb::kUpdateTags));
    body.append(r.p, static_cast<usize>(r.end - r.p));
    if (!proto::frame_raw(frame, g.s_.compression_threshold, {body.data, body.len})) return;
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        // PlayerAdvancements.reload: read as from its file, by somebody whose client has nothing yet. (Of a server without them -
        // the option players.advancements - a client was told that there are none, and that is still so.)
        if (LIKELY(g.has_.advancements)) {
            Advancements& mine = g.players_[pi].records.advancements;
            base::ByteBuf kept;
            mine.save(kept);
            Advancements anew;
            if (anew.load({kept.data, kept.len})) {
                anew.noted = mine.noted;
                mine = std::move(anew);
                g.begin_advancements(pi);
            }
        }
        g.out(pi).append(frame.data, frame.len);
    }
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        g.out(pi).append(g.recipes_frame_.data, g.recipes_frame_.len);
        g.send_recipe_book(pi);
    }
}

cmd::Source Game::Packs::sender(const Game& g) {
    cmd::Source s = g.console_source();
    s.level = cmd::kGamemasters;
    s.silent = true;
    // "ServerLevel level = this.findRespawnDimension()"
    if (g.world_spawn_.has) s.dimension = g.world_spawn_.dimension;
    return s;
}

void Game::Packs::tick(Game& g) {
    Packs& p = *g.packs_;
    if (std::exchange(p.post_reload, false)) run(g, p.loading, sender(g));
    if (!p.ticking.empty()) run(g, p.ticking, sender(g));
    g.functions_tick_ = !p.ticking.empty();
}

// TimerQueue.tick. (A function that puts itself off again comes back in a later tick: `/schedule` takes no time of nought.)
void Game::Packs::tick_timers(Game& g) {
    TimerQueue& timers = g.shared_.timers();
    const i64 now = static_cast<i64>(g.time_);
    std::vector<std::string> functions;
    for (ScheduledFunction due; timers.take(now, due);) {
        functions.clear();
        if (due.tag)
            functions = ids_of(*g.library_, due.function);
        else if (g.library_->function(due.function))
            functions.push_back(due.function);
        if (!functions.empty()) run(g, functions, sender(g));
    }
}

// (The agent `engine` runs functions: this is where its Game::run_functions is called, and nothing else of this file knows how it
// is done. Until it is there each line is run as if it was typed - by somebody who may do what the lines may, for it is read once
// more -, and a macro's not at all.)
void Game::Packs::run(Game& g, const std::vector<std::string>& functions, const cmd::Source& source) {
    const std::shared_ptr<const packs::Library> library = g.library_;  // (a line may be `/reload`)
    cmd::Source as = source;
    as.level = library->level;
    for (const std::string& id : functions) {
        const packs::Function* const f = library->function(id);
        if (!f || packs::is_macro(*f)) continue;
        for (const std::string& line : f->lines) g.run_command(as, line);
    }
}

// ---------------------------------------------------------------------------- lines that wait

bool Game::Packs::waits(Game& g, const cmd::Source& source, std::string_view line) {
    Packs& p = *g.packs_;
    if (LIKELY(p.asked.empty() && p.lines.empty())) return false;
    const std::string_view word = line.substr(0, line.find(' '));
    if (word == "stop") return false;
    const bool about_packs = word == "reload" || word == "datapack" || word == "function" || word == "schedule";
    const auto mine = [&](const auto& one) { return same_source(one.source, source); };
    if (!about_packs && std::none_of(p.asked.begin(), p.asked.end(), mine) && std::none_of(p.lines.begin(), p.lines.end(), mine))
        return false;
    const usize most = source.player == cmd::kNone ? kMostOfConsole : kMostWaiting;
    if (static_cast<usize>(std::count_if(p.lines.begin(), p.lines.end(), mine)) >= most) {
        g.command_failure(source, Text::literal("Too many lines wait for the data packs to be read: this one is not done"));
        return true;
    }
    p.lines.push_back({source, std::string(line), p.ids});
    return true;
}

// Each as if it was typed now: its player is where it is now, and may do what it may now - vanilla reads the packet when it has
// read the packs. (One whose player has gone is not read there either.)
//
// A line waits for what was asked before it, by whomever, and what one of these asks the rest wait for. What a function asks with
// every tick is asked behind them, and holds nobody up.
void Game::Packs::run_lines(Game& g) {
    Packs& p = *g.packs_;
    u32 ids = p.ids;
    while (!p.lines.empty()) {
        if (p.ids != ids) {  // (the line before this one has asked for something)
            ids = p.ids;
            for (Line& l : p.lines) l.behind = ids;
        }
        if (!p.asked.empty() && p.asked.front().id <= p.lines.front().behind) return;  // (they are answered in their order)
        const Line next = std::move(p.lines.front());
        p.lines.pop_front();
        if (next.source.player == cmd::kNone) {
            g.run_command(g.console_source({{}, next.source.listener}), next.line);
            continue;
        }
        const u32 pi = g.player_of(next.source);
        if (pi == Game::kNone) continue;
        cmd::Source source = g.source_of(pi);
        source.signs = next.source.signs;
        g.run_command(source, next.line);
    }
}

void Game::Packs::drop_lines(Game& g) {
    for (const Line& l : g.packs_->lines) g.not_done(l.source, l.line);
    g.packs_->lines.clear();
}

}  // namespace server
