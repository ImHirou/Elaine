// SPDX-License-Identifier: GPL-3.0-or-later
// What the six commands of server/commands/assorted.hpp have in common.
#include "server/commands/assorted.hpp"

#include <algorithm>

#include "nbt/snbt.hpp"
#include "server/commands/spread.hpp"

namespace server {

using text::Color;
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
            n.yaw = g.ents_.yaw[row], n.pitch = g.ents_.pitch[row];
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

Uuid Game::Assorted::told(const Game& g, const cmd::Source& source) {
    const u32 pi = g.player_of(source);
    return pi != kNone ? g.players_[pi].uuid : Uuid{};
}

// CommandSourceStack.sendSuccess, sendFailure, some time after the line was run. Its player may be in another dimension by then,
// where the source it was says nothing any more: that one is told by a line of the server's own, which finds anybody. (Whoever
// has left is told nothing; the operators are, as in vanilla.)
void Game::Assorted::answer(Game& g, const cmd::Source& source, const Uuid& who, const Text& text, bool success, bool broadcast) {
    if (who != Uuid{} && !source.silent && !g.remote(source) && g.ents_.find(who) == kNone && g.others_.who(who)) {
        if (success && !g.send_command_feedback_) return;
        base::ByteBuf tag;
        if (success)
            text.encode(tag);
        else
            Text().append(text).color(Color::kRed).encode(tag);
        nbt::Doc doc;
        if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
        std::string line = "tellraw " + text::uuid_string(who) + " ";
        nbt::print_snbt(doc.root(), line);
        cmd::Source server = g.console_source();
        server.silent = true;
        g.run_command(server, line);
        return;
    }
    if (success)
        g.command_success(source, text, broadcast);
    else
        g.command_failure(source, text);
}

}  // namespace server
