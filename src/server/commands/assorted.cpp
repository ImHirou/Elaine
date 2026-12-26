// SPDX-License-Identifier: GPL-3.0-or-later
// What the six commands of server/commands/assorted.hpp have in common.
#include "server/commands/assorted.hpp"

#include <algorithm>

#include "server/commands/spread.hpp"

namespace server {

using text::Text;

bool Game::Assorted::whom(cmd::Invocation& in, std::string_view argument, std::vector<cmd::Named>& out) {
    Game& g = in.game;
    const cmd::Selector& sel = in.value(argument)->selector;
    out.clear();
    if (const cmd::NamedList* list = in.named_for(sel)) {
        out = list->all;
    } else {
        // (They are all here, and may be thousands: what each is called is asked of those it is asked of.)
        std::vector<u32> slots;
        g.select(sel, in.source, false, slots);
        out.reserve(slots.size());
        for (const u32 slot : slots) {
            const u32 row = g.ents_.by_slot(slot);
            cmd::Named& n = out.emplace_back();
            n.uuid = g.ents_.uuid[row];
            n.game = static_cast<u8>(g.dimension_);
            n.player = row < g.players_.size();
            if (n.player) n.name = g.players_[row].name;
            n.slot = slot;
            n.type = g.ents_.type[row];
        }
    }
    return !out.empty() || in.fail(Text::translatable("argument.entity.notfound.entity"));
}

bool Game::Assorted::suggest(Game& g, u32 player, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
    if (asked.type == cmd::Type::kStopwatch) {  // "suggestResource(server.getStopwatches().ids(), p)"
        for (std::string& id : g.shared_.stopwatches().ids())
            if (cmd::suggests_resource(asked.typed, id)) out.push_back(std::move(id));
        return true;
    }
    if (asked.list == "random_sequences") {  // RandomCommand.suggestRandomSequence: forAllSequences
        for (const RandomSequence& s : Shared::Held(g.shared_).sequences()) out.push_back(s.name);
        return true;
    }
    if (asked.list == "tags") {  // "TagCommand.getTags(EntityArgument.getEntities(c, "targets"))"
        // (Of whom the selector names in this dimension: nobody asks the others for what is only being typed.)
        for (const cmd::Parsed::Step& s : asked.steps) {
            if (!s.has_value || s.value.type != cmd::Type::kEntities) continue;
            std::vector<u32> slots;
            g.select(s.value.selector, g.source_of(player), false, slots);
            for (const u32 slot : slots)
                if (const entity::Cold* c = g.ents_.cold(g.ents_.by_slot(slot)))
                    out.insert(out.end(), c->tags.begin(), c->tags.end());
        }
        return true;
    }
    return false;
}

Game::Assorted::Waits& Game::Assorted::waits(Game& g) {
    if (!g.assorted_) g.assorted_ = std::make_shared<Waits>();
    return *static_cast<Waits*>(g.assorted_.get());
}

void Game::Assorted::tend(Game& g) {
    const std::shared_ptr<Waits> w =
        std::static_pointer_cast<Waits>(g.assorted_);  // (what is answered runs a line, perhaps, which may wait anew)
    for (usize i = 0; i < w->questions.size();) {
        std::shared_ptr<const FullProfile> found;
        if (!g.shared_.profiles().take(w->questions[i].number, found)) {
            ++i;
            continue;
        }
        const Question q = std::move(w->questions[i]);
        w->questions.erase(w->questions.begin() + static_cast<std::ptrdiff_t>(i));
        answer_question(g, q, found.get());
    }
    if (!w->spreads.empty()) tend_spreads(g, *w);
    if (w->questions.empty() && w->spreads.empty()) g.assorted_.reset();
}

void Game::Assorted::stop(Game& g) {
    const std::shared_ptr<Waits> w = std::static_pointer_cast<Waits>(g.assorted_);
    if (!w) return;
    for (const Question& q : w->questions) g.not_done(found_again(g, q.source, q.who), q.line);
    stop_spreads(g, *w);
    g.assorted_.reset();
}

// (Of a line that another dimension has sent here - `execute in` - its source says who it is.)
Uuid Game::Assorted::told(const Game& g, const cmd::Source& source) {
    if (g.remote(source)) return source.player != cmd::kNone ? source.uuid : Uuid{};
    const u32 pi = g.player_of(source);
    return pi != kNone ? g.players_[pi].uuid : Uuid{};
}

// The source as it can be told something now: its player may have gone to another dimension since, and that one's game has it
// (Game::on_errand finds it there by its UUID). Of nobody, and of somebody who has left: as it was.
cmd::Source Game::Assorted::found_again(Game& g, const cmd::Source& source, const Uuid& who) {
    cmd::Source now = source;
    if (who == Uuid{}) return now;
    if (const u32 row = g.ents_.find(who); row < g.players_.size()) {
        now.home = cmd::Source::kHere;
        now.player = row;
        now.entity = g.ents_.handle(row);
    } else if (const Roster::Row* const away = g.others_.who(who)) {
        now.home = away->dimension;
        now.uuid = who;
    }
    return now;
}

// CommandSourceStack.sendSuccess, sendFailure, some time after the line was run: to who ran it, wherever that is by then, and -
// of what was done - to the operators.
void Game::Assorted::answer(Game& g, const cmd::Source& source, const Uuid& who, const Text& text, bool success, bool broadcast) {
    const cmd::Source now = found_again(g, source, who);
    if (success)
        g.command_success(now, text, broadcast);
    else
        g.command_failure(now, text);
}

}  // namespace server
