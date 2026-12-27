// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/packs.hpp"
#include "server/entities/enchantment_effects.hpp"

#include <algorithm>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "item/recipes.hpp"
#include "proto/frame.hpp"
#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "server/commands/run.hpp"
#include "server/packs/functions.hpp"
#include "server/packs/standstill.hpp"
#include "server/packs/templates.hpp"
#include "server/packs/timers.hpp"
#include "server/records/advancement_set.hpp"
#include "worldgen/place.hpp"

namespace server {

using text::Text;

namespace {

constexpr std::string_view kTickTag = "minecraft:tick", kLoadTag = "minecraft:load";

std::vector<u32> held_by(const packs::Library& library, std::string_view tag) {
    const packs::FunctionTag* const t = library.function_tag(tag);
    return t ? t->functions : std::vector<u32>();
}

// A line that asks for packs, or names something they hold - a function, a table, a predicate, a modifier, a number, a structure,
// an advancement, a test -, wherever in it that stands: it is nothing until they are read. In vanilla no line is, whoever typed
// it and whatever it says: `/reload` stands still until they are there ("this.managedBlock(result::isDone)",
// MinecraftServer.reloadResources), and what players send and what is typed on the console is read between two ticks.
bool about_packs(std::string_view line) {
    const auto has = [&](std::string_view what) { return line.find(what) != std::string_view::npos; };
    std::string_view word = line.substr(0, line.find(' '));
    if (word == "execute") {  // ("execute ... run <command>": the last, for what is said may have the word in it as well)
        if (has(" function ") || has(" predicate ")) return true;
        const usize run = line.rfind(" run ");
        if (line.substr(0, run).find('#') != std::string_view::npos) return true;  // (a tag: as below)
        if (run != std::string_view::npos) {
            line.remove_prefix(run + 5);
            word = line.substr(0, line.find(' '));
        }
    }
    constexpr std::string_view kTheirs[] = {"reload", "datapack",    "function", "schedule", "loot", "recipe",
                                            "place",  "advancement", "compute",  "test",     "debug"};
    // (A tag: `#x:mine`. What somebody says may have such a word in it as well, and it is no tag there.)
    constexpr std::string_view kWords[] = {"say", "me", "msg", "tell", "w", "teammsg", "tm", "ban", "ban-ip", "kick"};
    const bool names_tags = has("#") && std::find(std::begin(kWords), std::end(kWords), word) == std::end(kWords);
    return names_tags || std::find(std::begin(kTheirs), std::end(kTheirs), word) != std::end(kTheirs) || has("predicate=") ||
           has("advancements=") || (word == "item" && (has(" modify ") || has(" from "))) || (word == "data" && has(" compute "));
}

// Whoever types: a player, or the console - which is neither a command block nor what runs the functions of a pack.
bool same_source(const cmd::Source& a, const cmd::Source& b) {
    if (a.told == cmd::Source::kPlayer || b.told == cmd::Source::kPlayer) return a.told == b.told && a.ear == b.ear;
    return a.ear == b.ear && a.block == b.block && a.silent == b.silent;  // (a cart's ear is its handle, a console's nought)
}

}  // namespace

// ---------------------------------------------------------------------------- what the loop calls

void Game::Packs::begin(Game& g) {
    g.packs_ = std::make_unique<Packs>();
    Packs& p = *g.packs_;
    p.repository = g.info_.packs.repository ? g.info_.packs.repository : std::make_shared<const packs::Repository>();
    if (g.info_.packs.library) g.library_ = g.info_.packs.library;
    finds(g);
    Enchants::library_changed(g);
    g.frame_recipes();
    g.renumber_advancements(advancement::kOwn);
    took(g);
    if (g.dimension_ == kOverworldDimension) g.shared_.templates().set_packs(packs::source_of(g.library_->templates));
}

// Whoever asks for a tag by its name - a predicate, a component, an argument - knows no game, nor does what crafts and cooks, or
// asks what an advancement is and what a criterion wants: they find them as this thread's.
void Game::Packs::finds(const Game& g) {
    proto::t_tags = g.library_->tags.get();
    item::use_recipes(g.library_->recipes.get());
    item::t_own_numbers = g.library_->loot->own_numbers;
    const packs::Advancements* const own = g.library_->advancements.get();
    advancement::t_tables = own ? &own->tables : &advancement::kOwn;
    criteria::t_rows = advancement::t_tables->asks;
}

// ServerFunctionManager.replaceLibrary: "postReload(library)".
void Game::Packs::took(Game& g) {
    if (g.dimension_ != kOverworldDimension) return;
    Packs& p = *g.packs_;
    p.loading = held_by(*g.library_, kLoadTag);
    p.ticking = held_by(*g.library_, kTickTag);
    p.post_reload = true;
    g.functions_tick_ = !p.loading.empty() || !p.ticking.empty();
}

void Game::Packs::hear(Game& g, std::unique_ptr<PackWord> word) {
    Packs& p = *g.packs_;
    if (word->library) {  // (once this mail is read: what has others stand reads mail itself)
        p.anew = std::move(word);
        return;
    }
    if (word->repository) p.repository = word->repository;
    answer(g, *word);
}

void Game::Packs::see_to_news(Game& g) {
    Packs& p = *g.packs_;
    std::unique_ptr<PackWord> word = std::move(p.anew);
    if (!put_in_force(g, *word))
        p.anew = std::move(word);
    else
        p.tries = {};
}

// MinecraftServer.reloadResources, where the packs are read: "this.resources.close(); this.resources = newResources; ...",
// between two ticks of its one thread. Here every game stands in the middle of nothing meanwhile, and every worker if the
// program's tables change (server/packs/standstill.hpp): so there is one moment behind which everybody reads what the new packs
// say, and nobody before, and no line begins with the ones and ends with the others. Little is done in it. What follows from it
// in a dimension each game does by itself when it goes on, all of them at once.
//
// One that is in the middle of a long tick is not waited for by all the others: it is tried again, and again (Tries), for ten
// seconds - then what was read is thrown away, and whoever asked for it told so.
bool Game::Packs::put_in_force(Game& g, PackWord& word) {
    Packs& p = *g.packs_;
    const u64 began = base::now_ns(), span = p.tries.span(began);
    u32 others = 0, late = 0;
    for (const u32 d : g.there_) {
        if (d == g.dimension_) continue;
        const u32 owner = owner_of_dimension(d);
        others |= 1u << owner;
        // (It has not looped for longer than it would be waited for: nobody need stand to find that out.)
        if (UNLIKELY((g.tick_ms_ - g.seen_[owner].moved_ms) * base::kNsPerMs > std::max(span, Tries::kFirstNs)))
            late |= 1u << owner;
    }
    Standstill::Came came = Standstill::kLate;
    if (late != 0) {
        p.missing = late;
    } else if (span != 0) {
        // (A test's server has the workers stand with every other library whether anything changes for them or not: few of its
        // packs change a table.)
        const bool tables =
            g.info_.in_force->changes(word.library->tables) || (UNLIKELY(g.s_.tick_on_ping) && word.library->version % 2 != 0);
        std::shared_ptr<const void> forgotten;
        {
            const Standstill all(g.floor_, others, tables ? &g.workers_ : nullptr, span);
            came = all.came, p.missing = all.missing;
            if (came == Standstill::kAll) {
                g.info_.in_force->put(word.library->tables);
                // (StructureTemplateManager.onResourceManagerReload: of these the server has one.)
                forgotten = g.shared_.templates().set_packs(packs::source_of(word.library->templates));
                std::shared_ptr<const packs::Library> library = word.library;
                const InOneGo whole(g);
                for (const u32 d : g.there_)
                    if (d != g.dimension_)
                        g.call_there(
                            d,
                            [](void* there, void* what) {
                                static_cast<Game*>(there)->packs_->next =
                                    *static_cast<const std::shared_ptr<const packs::Library>*>(what);
                            },
                            &library);
            }
        }
        const u64 now = base::now_ns();
        if (came == Standstill::kAll) {
            LOG_DEBUG("The data packs are in force: the other dimensions have stood still for %.2f ms at the most",
                      static_cast<double>(now - began) / static_cast<double>(base::kNsPerMs));
            // (What nobody has any more is a worker's to let go of.)
            g.workers_.submit({[](base::Task& t) { delete static_cast<std::shared_ptr<const void>*>(t.data); }, nullptr, nullptr,
                               new std::shared_ptr<const void>(std::move(forgotten)), 0, 0, 0, 0});
            g.workers_.kick();
        } else if (came != Standstill::kStops) {
            p.tries.failed(now);
        }
    }
    const u64 now = base::now_ns();
    if ((came == Standstill::kLate || came == Standstill::kAtIt) && !p.tries.over(now)) return false;
    const bool done = came == Standstill::kAll;
    if (!done && came != Standstill::kStops) {
        std::string who;
        for (const u32 d : g.there_)
            if (p.missing >> owner_of_dimension(d) & 1) who += (who.empty() ? "" : " and ") + std::string(kDimensions[d].name);
        LOG_ERROR("Failed to execute reload: in %.1f seconds %s. What there was is kept",
                  static_cast<double>(p.tries.took(now)) / static_cast<double>(base::kNsPerSec),
                  who.empty() ? "there was no moment at which no worker was in the middle of something"
                              : (who + " did not come to the end of a tick").c_str());
    }
    g.box_.send_as(kHub, MailKind::kPacks, PackTaken{word.library->version, done ? PackTaken::kInForce : PackTaken::kRefused});
    if (done) {
        p.repository = word.repository;
        p.next = word.library;
        take_over(g);
    } else {
        word.outcome = PackWord::kFailed;
    }
    // (Whoever has asked in another dimension is answered by the hub, which has the next request to see to as well.)
    g.box_.flush();
    answer(g, word);
    return true;
}

void Game::Packs::behind(void* game) {
    Game& g = *static_cast<Game*>(game);
    if (!g.packs_ || !g.packs_->next) return;  // (whoever had it stand by has not come to it)
    take_over(g);
    g.box_.flush();  // (it may sleep on from here)
}

// Everything this game has made of the packs before is made of these: the first that it does with them, in the middle of nothing.
void Game::Packs::take_over(Game& g) {
    Packs& p = *g.packs_;
    // (The one before goes when what there is of its numbers has gone along: the books, everybody's progress. The books are
    // first: an advancement that is made as it is counted anew may teach a recipe.)
    const std::shared_ptr<const packs::Library> was = std::exchange(g.library_, std::exchange(p.next, nullptr));
    p.telling |= g.library_->parts != was->parts;
    finds(g);
    if (g.library_->tables != was->tables) {
        g.world_.follow_state_tables();
        // (What rests does so by what the tables said: that what it stands on holds it, that nothing here does anything to it.)
        for (u32 slot = 0; slot < g.movers_.size(); ++slot)
            if (g.movers_[slot].asleep) g.wake(slot);
    }
    Enchants::library_changed(g);
    g.follow_recipes(was->recipes);
    if (g.library_->advancements != was->advancements)
        g.renumber_advancements(was->advancements ? was->advancements->tables : advancement::kOwn);
    g.packs_changed();
    took(g);
    g.box_.send_as(kHub, MailKind::kPacks, PackTaken{g.library_->version, PackTaken::kLetGo});
}

void Game::Packs::answer(Game& g, const PackWord& word) {
    Packs& p = *g.packs_;
    if (word.answers == 0) return;
    const auto at = std::find_if(p.asked.begin(), p.asked.end(), [&](const Asked& a) { return a.id == word.answers; });
    if (at == p.asked.end()) return;
    const Asked asked = std::move(*at);
    p.asked.erase(at);
    answer(g, asked, word);
}

// PlayerList.reloadResources tells every client all of it, in the tick of the reload: its advancements, whole (they come with the
// player's next tick), the tags, what its screens ask about recipes, its recipe book. Here a client is told what is another than
// it has - as a rule nothing. **The tags are told to all at once**, as there: a client moves by them - what it climbs, what it
// swims in, where it stands on a fence -, and is held to them from now on; they are one frame, which is made once. Of the rest so
// many are told in a loop as leave it its time: of one, a packet of its advancements is put together and deflated for it alone.
// (saveAll ahead of it is left out: nothing of a player is read again from its file.)
void Game::Packs::tell_tags(Game& g, u32 pi) {
    // ClientboundUpdateTagsPacket: the same body as in the configuration state, under this state's number.
    Packs& p = *g.packs_;
    if (const auto now = g.library_->parts.tags; p.tags_framed != now) {
        const std::span<const u8> tags = (g.library_->tags ? *g.library_->tags : proto::Tags::of_the_jar()).body();
        base::ByteBuf body(static_cast<u32>(tags.size() + 8));
        body.commit(proto::put_varint(body.reserve(5), proto::ids::play::cb::kUpdateTags));
        body.append(tags.data(), tags.size());
        p.tags_frame.clear();
        proto::frame_raw(p.tags_frame, g.s_.compression_threshold, {body.data, body.len});
        p.tags_framed = now;
    }
    g.out(pi).append(p.tags_frame.data, p.tags_frame.len);
}

void Game::Packs::tell(Game& g, u32 pi, const packs::Parts& had) {
    const packs::Parts& now = g.library_->parts;
    // (PlayerAdvancements.reload: its progress was read anew as the library was taken over - Game::renumber_advancements - by
    // somebody whose client has nothing yet, so all of it is what there is to tell.)
    if (now.advancements != had.advancements && g.has_.advancements) g.note_advancements(pi);
    if (now.recipes != had.recipes) {
        g.out(pi).append(g.recipes_frame_.data, g.recipes_frame_.len);
        g.send_recipe_book(pi);
    }
}

void Game::Packs::tell_some(Game& g) {
    for (u32 pi = 0; pi < g.players_.size(); ++pi)
        if (const auto now = g.library_->parts.tags; std::exchange(g.players_[pi].packs_told.tags, now) != now) tell_tags(g, pi);
    u32 left = kToldALoop;
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        packs::Parts& told = g.players_[pi].packs_told;
        if (LIKELY(told == g.library_->parts)) continue;
        if (left-- == 0) return;
        tell(g, pi, std::exchange(told, g.library_->parts));
    }
    g.packs_->telling = false;
    g.packs_->tags_frame.reset(), g.packs_->tags_framed = 0;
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
    if (std::exchange(p.post_reload, false)) g.run_functions(p.loading, sender(g));
    if (!p.ticking.empty()) g.run_functions(p.ticking, sender(g));
    g.functions_tick_ = !p.ticking.empty();
}

// TimerQueue.tick. (A function that puts itself off again comes back in a later tick: `/schedule` takes no time of nought.)
void Game::Packs::tick_timers(Game& g) {
    TimerQueue& timers = g.shared_.timers();
    const i64 now = static_cast<i64>(g.time_);
    for (ScheduledFunction due; timers.take(now, due);) {
        const packs::Library& library = *g.library_;
        if (due.tag) {
            if (const packs::FunctionTag* const tag = library.function_tag(due.function))
                g.run_functions(tag->functions, sender(g));
        } else if (const packs::Function* const function = library.function(due.function)) {
            const u32 at = static_cast<u32>(function - library.functions->all.data());
            g.run_functions(std::span<const u32>(&at, 1), sender(g));
        }
    }
}

// ---------------------------------------------------------------------------- lines that wait

struct Game::Packs::Reading {
    Game* game;
    u32 id;
    std::string name;                             // of a template
    const worldgen::NoiseWorld* world = nullptr;  // ...or a structure, which starts in it: anywhere
    u32 structure = 0;
};
void Game::Packs::read_work(base::Task& t) {
    const auto& r = *static_cast<const Reading*>(t.data);
    if (r.world) {
        worldgen::OwnStart unused;
        worldgen::start_anywhere({*r.world}, r.structure, 0, 0, unused);
    } else {
        r.game->shared_.templates().get(r.name);
    }
}
void Game::Packs::read_done(base::Task& t) {
    const std::unique_ptr<Reading> r(static_cast<Reading*>(t.data));
    --r->game->structures_out_;
    std::erase_if(r->game->packs_->asked, [&](const Asked& a) { return a.id == r->id; });
}

bool Game::Packs::reads_first(Game& g, const cmd::Source& source, std::string_view line) {
    constexpr std::string_view kPlace = "place template ", kStart = "place structure ";
    const bool starts = line.starts_with(kStart);
    if (LIKELY(!line.starts_with(kPlace) && !starts) || source.level < cmd::kGamemasters) return false;
    line.remove_prefix(starts ? kStart.size() : kPlace.size());
    Packs& p = *g.packs_;
    proto::Identifier id;
    if (p.asked.size() >= kMostAsked || !proto::parse_identifier(line.substr(0, line.find(' ')), id)) return false;
    std::string name = std::string(id.ns) + ":" + std::string(id.path);
    auto reading = std::make_unique<Reading>(&g, 0u, std::move(name));
    if (starts) {
        const u32 structure = worldgen::find_structure(reading->name);
        if (structure == ~0u || !worldgen::starts_of_templates(structure) || !p.started.insert(structure).second) return false;
        reading->world = &g.place_world().world, reading->structure = structure;
    } else if (!g.shared_.templates().takes_long(reading->name)) {
        return false;
    }
    Asked asked;
    asked.id = ++p.ids;
    asked.what = PackRequest::kWait;
    asked.source = source;
    asked.since_ms = g.tick_ms_;
    ++g.structures_out_;
    reading->id = asked.id;
    g.workers_.submit_long({&read_work, &read_done, &g, reading.release(), 0, 0, 0, 0}, 8);
    g.workers_.kick();
    p.asked.push_back(std::move(asked));
    return true;
}

bool Game::Packs::waits(Game& g, const cmd::Source& source, std::string_view line) {
    Packs& p = *g.packs_;
    // Nothing holds it up, but for what it has to have read itself.
    const auto reads = [&] {
        if (LIKELY(!reads_first(g, source, line))) return false;
        p.lines.push_back({source, std::string(line), g.text_name(source), p.ids, g.tick_ms_ + kMostWaitMs, g.tick_ms_, p.ids});
        return true;
    };
    if (LIKELY(p.asked.empty() && p.lines.empty())) return reads();
    // What comes by RCON is a task (DedicatedServer.runCommand: "executeBlocking"), and those vanilla does while it stands still
    // for a reload (BlockableEventLoop.managedBlock: "if (!this.pollTask()) this.waitForTasks()"): with the packs there were. Of
    // the connection that has asked for one there is nothing: it has one line at a time.
    if (source.told == cmd::Source::kRemote) return reads();
    if (line.substr(0, line.find(' ')) == "stop") return false;
    const auto mine = [&](const auto& one) { return same_source(one.source, source); };
    u64 until = kNever;
    if (!about_packs(line)) {
        // Behind what the same source has asked for, and behind its lines that wait: for two seconds from when that was typed,
        // and what is typed later than that waits for nothing.
        until = 0;
        for (const Asked& a : p.asked)
            if (mine(a)) until = std::max(until, a.since_ms + kMostWaitMs);
        for (const Line& l : p.lines)
            if (mine(l)) until = std::max(until, l.until_ms != kNever ? l.until_ms : l.since_ms + kMostWaitMs);
        if (g.tick_ms_ >= until) return reads();
    }
    const usize most = source.told == cmd::Source::kPlayer ? kMostWaiting : kMostOfConsole;
    if (static_cast<usize>(std::count_if(p.lines.begin(), p.lines.end(), mine)) >= most) {
        g.command_failure(source, Text::literal("Too many lines wait for the data packs to be read: this one is not done"));
        return true;
    }
    p.lines.push_back({source, std::string(line), g.text_name(source), p.ids, until, g.tick_ms_, 0});
    return true;
}

// Each as if it was typed now: its player is where it is now, and may do what it may now - vanilla reads the packet when it has
// read the packs. (One whose player has left is not read there either; whoever went to another dimension has its lines there.)
//
// A line waits for what was asked before it, by whomever, and what one of these asks the rest wait for. What a function asks with
// every tick is asked behind them, and holds nobody up.
void Game::Packs::run_lines(Game& g) {
    Packs& p = *g.packs_;
    std::vector<cmd::Source> stuck;  // whose line has been put off in this loop: what they typed behind it waits with it
    for (usize i = 0; i < p.lines.size();) {
        // (They are answered in their order: what this one waits for is still asked where the first of them is.)
        Line& at = p.lines[i];
        if (UNLIKELY(std::any_of(stuck.begin(), stuck.end(), [&](const cmd::Source& s) { return same_source(s, at.source); }))) {
            ++i;
            continue;
        }
        const bool open = at.reading
                              ? std::any_of(p.asked.begin(), p.asked.end(), [&](const Asked& a) { return a.id == at.reading; })
                              : !p.asked.empty() && p.asked.front().id <= at.behind;
        if (open && g.tick_ms_ < at.until_ms) {
            ++i;
            continue;
        }
        // It has asked for something: whoever is behind it waits for that, two seconds from now. (Nobody types a line while one
        // is run, but a list may have become shorter: whoever it was about has gone.)
        const auto wait_behind = [&](usize from) {
            for (usize k = from; k < p.lines.size(); ++k) {
                p.lines[k].behind = p.ids;
                if (p.lines[k].until_ms != kNever) p.lines[k].until_ms = g.tick_ms_ + kMostWaitMs;
            }
        };
        if (at.reading == 0 && UNLIKELY(reads_first(g, at.source, at.line))) {
            at.reading = p.ids, at.until_ms = g.tick_ms_ + kMostWaitMs;
            wait_behind(++i);
            continue;
        }
        const Line next = std::move(p.lines[i]);
        p.lines.erase(p.lines.begin() + static_cast<std::ptrdiff_t>(i));
        const u32 ids = p.ids;
        bool waits = false;
        if (next.source.told != cmd::Source::kPlayer) {
            waits = run_typed(g, g.console_source({{}, next.source.listener}), next.line, next.since_ms, i);
        } else if (const u32 pi = g.told_row(next.source); pi != Game::kNone) {
            cmd::Source source = g.source_of(pi);
            source.signing = next.source.signing;  // (checked as it was typed: what a client signs is one chain)
            waits = run_typed(g, source, next.line, next.since_ms, i);
        } else {
            LOG_INFO("%s has left, and this is not done: /%s", next.name.c_str(), next.line.c_str());
        }
        if (UNLIKELY(waits)) stuck.push_back(next.source), ++i;
        if (p.ids != ids) wait_behind(i);
    }
}

bool Game::Packs::run_typed(Game& g, const cmd::Source& source, std::string_view line, u64 since_ms, usize place) {
    Run& run = *g.run_;
    const Run::Typed typed{&source, line, since_ms, place};
    run.typed = &typed;
    g.run_command(source, line);
    run.typed = nullptr;
    return std::exchange(run.put_off, false);
}

// Who is online is in PlayerList and in a level at every moment in vanilla. Here somebody who goes through a portal is in no
// dimension until the other side is found or made, which is a worker's (dimensions.md, "Where this differs", 1 and 2): the list
// of who is online has them, and no game does. So whoever types `/kick Bob`, `/tp Bob ~ ~ ~`, `/give Bob stone` meanwhile waits
// for Bob, as they would there for the tick that makes the portal. (A line of a function or a command block does not: what stands
// behind it would have to wait as well. And what the list answers for - a bar's players, whose scores - asks for nobody.)
bool Game::Packs::waits_for(Game& g, const cmd::Selector& sel) {
    Packs& p = *g.packs_;
    Run& run = *g.run_;
    if (LIKELY(!run.undone()) || !(sel.by_name || sel.by_uuid)) return false;
    bool online = false;
    g.others_.each([&](const Roster::Row& row) { online |= sel.by_name ? same_name(row.name, sel.name) : row.uuid == sel.uuid; });
    if (!online || g.tick_ms_ - run.typed->since_ms > kMostOnTheWayMs) return false;
    const Run::Typed& t = *std::exchange(run.typed, nullptr);
    p.lines.insert(p.lines.begin() + static_cast<std::ptrdiff_t>(std::min(t.place, p.lines.size())),
                   {*t.source, std::string(t.line), g.text_name(*t.source), 0, g.tick_ms_ + kMostWaitMs, t.since_ms, 0});
    run.put_off = true;
    return true;
}

std::vector<std::pair<cmd::Source, std::string>> Game::Packs::take_lines(Game& g) {
    std::vector<std::pair<cmd::Source, std::string>> out;
    for (Line& l : g.packs_->lines) out.emplace_back(std::move(l.source), std::move(l.line));
    g.packs_->lines.clear();
    return out;
}

void Game::Packs::send_along(Game& g, u32 pi, std::vector<WaitingLine>& out) {
    const entity::Handle who = g.ents_.handle(pi);
    std::erase_if(g.packs_->lines, [&](Line& l) {
        if (l.source.told != cmd::Source::kPlayer || l.source.ear != who) return false;
        out.push_back({std::move(l.line), std::move(l.source.signing), l.until_ms});
        return true;
    });
}

// What it waits for was asked by the game it left, and is answered there. This one has what comes of it when the hub, which does
// one thing after the other, says that all that was asked before now is done.
void Game::Packs::arrive(Game& g, u32 pi, std::vector<WaitingLine> lines) {
    Packs& p = *g.packs_;
    auto request = std::make_unique<PackRequest>();
    request->what = PackRequest::kWait;
    Asked asked;
    asked.what = request->what;
    asked.id = request->id = ++p.ids;
    asked.source = g.source_of(pi);
    asked.since_ms = g.tick_ms_;
    g.box_.send(kHub, MailKind::kPacks, {}, std::move(request));
    for (WaitingLine& w : lines) {
        cmd::Source source = asked.source;
        source.signing = std::move(w.signing);
        p.lines.push_back({std::move(source), std::move(w.line), g.players_[pi].name, asked.id, w.until_ms, g.tick_ms_, 0});
    }
    p.asked.push_back(std::move(asked));
}

}  // namespace server
