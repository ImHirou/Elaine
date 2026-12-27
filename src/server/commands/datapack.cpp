// SPDX-License-Identifier: GPL-3.0-or-later
// /datapack (DataPackCommand) and /reload (ReloadCommand), and what comes of each when the packs have been read.
//
// A command asks and answers what it can say at once, in vanilla's words and order: "Reloading!" stands ahead of the reload there
// too. What only the disk knows is said when a worker has looked - what there is (`list`), whether there was one of that name
// (`create`), that a pack could not be read -; what the line returns is then what this game knew when it was run.
#include <algorithm>

#include "server/packs/metadata.hpp"
#include "server/packs/packs.hpp"
#include "server/records/scores.hpp"

namespace server {

using cmd::Invocation;
using packs::Pack;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// ComponentUtils.formatList: the one, or all of them with grey commas between.
Text format_list(std::vector<Text> each) {
    if (each.size() == 1) return std::move(each[0]);
    Text all;
    for (usize i = 0; i < each.size(); ++i) {
        if (i) all.append(Text::literal(", ").color(Color::kGray));
        all.append(std::move(each[i]));
    }
    return all;
}

// `/datapack list available`: "!selectedPacks.contains(p) && p.getRequestedFeatures().isSubsetOf(enabledFeatures)"
bool available(const packs::Repository& all, const Pack& p) {
    return !all.on(p.id) && packs::missing_features(p.features, all.features).empty();
}

enum Shown : u8 { kEnabled = 1, kAvailable = 2 };

i32 count_of(const packs::Repository& all, u8 which) {
    const auto n = std::count_if(all.available.begin(), all.available.end(), [&](const Pack& p) { return available(all, p); });
    return static_cast<i32>((which & kEnabled ? all.selected.size() : 0) + (which & kAvailable ? static_cast<usize>(n) : 0));
}

// FileUtil.isValidPathSegment: "[-._a-z0-9]+", and neither "." nor "..".
bool valid_segment(std::string_view s) {
    return !s.empty() && s != "." && s != ".." && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
    });
}
// FileUtil.isPathPartPortable: not RESERVED_WINDOWS_FILENAMES,
// ".*\\.|(?:COM|CLOCK\\$|CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\..*)?" of any case. (Of a valid segment, which has small letters
// alone.)
bool portable(std::string_view s) {
    if (s.ends_with('.')) return false;
    const std::string_view stem = s.substr(0, s.find('.'));
    for (const std::string_view reserved : {"com", "clock$", "con", "prn", "aux", "nul"})
        if (stem == reserved) return false;
    return !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9');
}

}  // namespace

// ---------------------------------------------------------------------------- what is asked of the hub

bool Game::Packs::busy(Invocation& in) {
    // (Whoever types has as much again: a pack that asks with every tick shuts nobody out.)
    const cmd::Source::Ear told = in.source.told;
    const bool typed =
        !in.source.silent && (told == cmd::Source::kPlayer || told == cmd::Source::kConsole || told == cmd::Source::kRemote);
    if (LIKELY(in.game.packs_->asked.size() < (typed ? 2 : 1) * kMostAsked)) return false;
    in.fail(Text::literal("The data packs are still being read, more than once: this is not done"));
    return true;
}

void Game::Packs::ask(Invocation& in, std::unique_ptr<PackRequest> request, Asked asked) {
    Game& g = in.game;
    Packs& p = *g.packs_;
    request->id = asked.id = ++p.ids;
    asked.what = request->what;
    asked.source = g.for_later(in.source, asked.what == PackRequest::kLook || asked.what == PackRequest::kCreate);
    asked.since_ms = g.tick_ms_;
    p.asked.push_back(std::move(asked));
    g.box_.send(kHub, MailKind::kPacks, {}, std::move(request));
}

void Game::Packs::answer(Game& g, const Asked& asked, const PackWord& word) {
    switch (asked.what) {
        case PackRequest::kLook: show_list(g, asked.source, asked.shown); break;
        case PackRequest::kCreate:
            if (word.outcome == PackWord::kDone)
                g.command_success(asked.source, tr("commands.datapack.create.success").arg(asked.name), true);
            else
                g.command_failure(asked.source, tr(word.outcome == PackWord::kExists ? "commands.datapack.create.already_exists"
                                                                                     : "commands.datapack.create.io_failure")
                                                    .arg(asked.name));
            break;
        default:  // ReloadCommand.reloadPacks: ".exceptionally(...)"
            if (word.outcome != PackWord::kDone) g.command_failure(asked.source, tr("commands.reload.failure"));
            break;
    }
}

// ---------------------------------------------------------------------------- /datapack

// listEnabledPacks, listAvailablePacks: a line each.
void Game::Packs::show_list(Game& g, const cmd::Source& source, u8 which) {
    const packs::Repository& all = *g.packs_->repository;
    const auto say = [&](std::string_view key, std::vector<Text> links) {
        const i32 n = static_cast<i32>(links.size());
        const std::string whole = "commands.datapack.list." + std::string(key);
        g.command_success(source, n == 0 ? tr(whole + ".none") : tr(whole + ".success").arg(n).arg(format_list(std::move(links))),
                          false);
    };
    if (which & kEnabled) {
        std::vector<Text> links;
        for (const std::string& id : all.selected)
            if (const Pack* const p = all.pack(id)) links.push_back(p->link(true));
        say("enabled", std::move(links));
    }
    if (which & kAvailable) {
        std::vector<Text> links;
        for (const Pack& p : all.available)
            if (available(all, p)) links.push_back(p.link(false));
        say("available", std::move(links));
    }
}

i32 Game::Packs::list(Invocation& in) {
    Asked asked;
    asked.shown = in.has("available") ? kAvailable : in.has("enabled") ? kEnabled : kEnabled | kAvailable;
    const i32 result = count_of(*in.game.packs_->repository, asked.shown);
    // (Nobody is shown anything of it: a function that asks with every tick has no worker open every pack for that.)
    if (in.source.silent) return result;
    // (Who follows the run reads what is known, and not later what a worker finds in the folder.)
    if (UNLIKELY(in.traced)) return show_list(in.game, in.source, asked.shown), result;
    if (busy(in)) return 0;
    auto look = std::make_unique<PackRequest>();
    look->what = PackRequest::kLook;
    ask(in, std::move(look), std::move(asked));
    return result;
}

// getPack: the pack an argument names, which is to be off (`enabling`) or on.
bool Game::Packs::pack_named(Invocation& in, std::string_view argument, bool enabling, std::string& out) {
    const packs::Repository& all = *in.game.packs_->repository;
    const std::string id(in.string(argument));
    const auto no = [&](std::string_view key) { return in.fail(tr(key).arg(id)) != 0; };
    const Pack* const p = all.pack(id);
    if (!p) return no("commands.datapack.unknown");
    const bool on = all.on(id);
    if (enabling && on) return no("commands.datapack.enable.failed");
    if (!enabling && !on) return no("commands.datapack.disable.failed");
    if (!enabling && p->of_a_feature()) return no("commands.datapack.disable.failed.feature");
    if (const std::string missing = packs::missing_features(p->features, all.features); !missing.empty())
        return in.fail(tr("commands.datapack.enable.failed.no_flags").arg(id).arg(missing)) != 0;
    out = id;
    return true;
}

i32 Game::Packs::enable(Invocation& in) {
    if (busy(in)) return 0;
    auto request = std::make_unique<PackRequest>();
    request->what = PackRequest::kEnable;
    if (!pack_named(in, "name", true, request->name)) return 0;
    const i32 where = in.which("after|before|last|first");
    request->where = where < 0 ? PackRequest::kTop : static_cast<PackRequest::Where>(PackRequest::kAfter + where);
    if ((where == 0 || where == 1) && !pack_named(in, "existing", false, request->beside)) return 0;
    const packs::Repository& all = *in.game.packs_->repository;
    in.success(tr("commands.datapack.modify.enable").arg(all.pack(request->name)->link(true)));
    const i32 result = static_cast<i32>(all.selected.size()) + 1;
    ask(in, std::move(request), {});
    return result;
}

i32 Game::Packs::disable(Invocation& in) {
    if (busy(in)) return 0;
    auto request = std::make_unique<PackRequest>();
    request->what = PackRequest::kDisable;
    if (!pack_named(in, "name", false, request->name)) return 0;
    const packs::Repository& all = *in.game.packs_->repository;
    if (request->name == packs::kVanilla)
        return in.fail(Text::literal("What the pack 'vanilla' holds is part of this server: it cannot be switched off"));
    in.success(tr("commands.datapack.modify.disable").arg(all.pack(request->name)->link(true)));
    const i32 result = static_cast<i32>(all.selected.size()) - 1;
    ask(in, std::move(request), {});
    return result;
}

i32 Game::Packs::create(Invocation& in) {
    if (busy(in)) return 0;
    auto request = std::make_unique<PackRequest>();
    request->what = PackRequest::kCreate;
    request->name = in.string("id");
    if (!Scores::resolved(in, "description", request->description)) return 0;
    if (!valid_segment(request->name)) return in.fail(tr("commands.datapack.create.invalid_name").arg(request->name));
    if (!portable(request->name)) return in.fail(tr("commands.datapack.create.invalid_full_name").arg(request->name));
    if (request->name.size() > 255) return in.fail(tr("commands.datapack.create.io_failure").arg(request->name));
    // (That there is one already is known of those that are packs; of any other folder of that name the worker says so.)
    if (in.game.packs_->repository->pack("file/" + request->name))
        return in.fail(tr("commands.datapack.create.already_exists").arg(request->name));
    Asked asked;
    asked.name = request->name;
    ask(in, std::move(request), std::move(asked));
    return 1;
}

// ---------------------------------------------------------------------------- /reload

i32 Game::Packs::reload(Invocation& in) {
    if (busy(in)) return 0;
    in.success(tr("commands.reload.success"));
    ask(in, std::make_unique<PackRequest>(), {});
    return 0;
}

// ---------------------------------------------------------------------------- suggestions

bool Game::Packs::suggest(Game& g, std::string_view list, std::vector<std::string>& out) {
    const packs::Repository& all = *g.packs_->repository;
    if (list == "packs_on") {  // SELECTED_PACKS
        for (const std::string& id : all.selected) out.push_back(packs::as_typed(id));
    } else if (list == "packs_off") {  // UNSELECTED_PACKS
        for (const Pack& p : all.available)
            if (available(all, p)) out.push_back(packs::as_typed(p.id));
    } else if (list == "scheduled") {
        // ScheduleCommand.SUGGEST_SCHEDULE: "getEventsIds().stream().map(Identifier::parse)" - which a tag's "#..." makes throw,
        // and then nothing is suggested at all. Here those are left out: `clear` takes no '#' either.
        for (std::string& name : g.shared_.timers().names())
            if (!name.starts_with('#')) out.push_back(std::move(name));
    } else {
        return false;
    }
    return true;
}

}  // namespace server
