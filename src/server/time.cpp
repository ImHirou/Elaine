// SPDX-License-Identifier: GPL-3.0-or-later
// The time of the world: its clocks, who is told of them and when, what is kept of them - and
// the suggestions a client asks the server for, which are about clocks so far. And how fast the
// game ticks, which is told the same way: to everyone, when it changes.
//
// The rules are vanilla's, read from the 26.3 jar; each function names what it follows:
//   MinecraftServer (tickChildren, forceGameTimeSynchronization), ServerClockManager (tick,
//   modifyClock, createFullSyncPacket, commandTimeMarkersForClock), PlayerList.sendLevelInfo,
//   Level.updateSkyBrightness, ServerCommandSuggestionsProvider, TimeCommand (suggestTimeMarker,
//   suggestTimelines), ServerTickRateManager. The clocks themselves are server/clock.*, the
//   tick rate's state is server/tick_rate.hpp.
//
// A client runs every clock it has been told of by itself - by the game time that passes, at
// the rate it was given - so what goes out is little: all clocks when a player joins, one clock
// when a command changes it, and every twentieth tick the game time alone, which is what the
// clocks of a client that fell behind catch up by.
#include "base/java_number.hpp"
#include "server/commands/access.hpp"
#include "server/commands/assorted.hpp"
#include "server/commands/land.hpp"
#include "server/game.hpp"
#include "server/items/loot_level.hpp"
#include "server/packs/environment.hpp"
#include "server/packs/packs.hpp"
#include "server/records/scores.hpp"
#include "server/tests/registry.hpp"

namespace server {

using namespace proto;
using text::Text;

namespace {
constexpr u32 kSyncEvery = 20;  // MinecraftServer.tickChildren: tickCount % 20 == 0
}

// ClockInstance.packNetworkState: a clock that does not run - its own pause, or the game rule -
// is one with rate 0 to a client.
cb::SetTime::Clock Game::clock_state(u32 clock) const {
    const Clock& c = clocks_[clock];
    return {clock, c.total_ticks, c.partial_tick, c.paused || !advance_time_ ? 0.0f : c.rate};
}

// ServerClockManager.tick - of a game that runs (`runs`: not one that is frozen) - then, on every
// twentieth tick, forceGameTimeSynchronization: the game time, as it is before this tick counts
// it on, and no clock. (Level.updateSkyBrightness follows in ServerLevel.tick, behind the weather.)
void Game::tick_clocks(bool runs) {
    if (runs && advance_time_)
        for (u32 i = 0, n = clock_count(); i < n; ++i) clocks_[i].tick();
    attributes_changed();
    if ((tick_ + 1) % kSyncEvery != 0 || paused_) return;
    if (!players_.empty()) broadcast(cb::SetTime{static_cast<i64>(time_), {}});
    sync_clocks();
}

// Every game has every clock and runs it by itself, as a client does; the game that owns one
// (clock_owner: the first dimension whose default it is) says how it stands, for a game that fell
// behind - or ran ahead - to set its copy right by (docs/conventions/dimensions.md, "Who owns what").
void Game::sync_clocks() {
    for (u32 clock = 0; clock < clock_count(); ++clock) {
        if (clock_owner(clock, there_) != dimension_) continue;
        const Clock& c = clocks_[clock];
        box_.send_as(kHub, MailKind::kClockSync,
                     ClockSync{clock, clock_changes_[clock], {c.total_ticks, c.partial_tick, c.rate, c.paused, {}}});
    }
}

// A clock as its owner has it. Taken only where it is no older than the changes this game has heard
// of that clock, no change of this game's own is on its way - and this game's copy is more than a
// second away: a copy that keeps the pace is left alone, so that games that tick together count the
// same on every run. Nobody is told: a client runs a clock by its own dimension's game time, and
// the clock a dimension shows is one its game owns.
void Game::hear_clocks(std::span<const u8> record) {
    ClockSync sync;
    if (record.size() != sizeof sync) return;
    std::memcpy(&sync, record.data(), sizeof sync);
    if (sync.clock >= clock_count() || sync.changes != clock_changes_[sync.clock]) return;
    if (unheard_.on_the_way(Setting::kClock, 0, sync.clock)) return;
    Clock& mine = clocks_[sync.clock];
    const i64 apart = sync.state.total_ticks - mine.total_ticks;
    if (apart >= -static_cast<i64>(kSyncEvery) && apart <= static_cast<i64>(kSyncEvery) && sync.state.rate == mine.rate &&
        (sync.state.paused != 0) == mine.paused)
        return;
    mine = {sync.state.total_ticks, sync.state.partial_tick, sync.state.rate, sync.state.paused != 0};
    attributes_changed();
    update_sky_brightness();
}

void Game::update_sky_brightness() {
    // (Level.updateSkyBrightness: "(int) (15.0f - environmentAttributes().getDimensionValue(SKY_LIGHT_LEVEL))")
    sky_darken_ = UNLIKELY(places_ != nullptr)
                      ? java_int(15.0f - places_->number(of_place::kGameplaySkyLightLevel))
                      : sky_darken(dim_.type, clocks_[reg::world_clock::kOverworld].total_ticks, rain_level_, thunder_level_);
}

// createFullSyncPacket, for someone who joins.
void Game::send_clocks(u32 pi) {
    cb::SetTime::Clock all[kMostClocks];
    const u32 n = clock_count();
    for (u32 i = 0; i < n; ++i) all[i] = clock_state(i);
    send(pi, cb::SetTime{static_cast<i64>(time_), {all, n}});
}

// modifyClock: everyone is told of the clock that was changed, at once; what is computed from
// it is computed again (invalidateTickCache). The clocks are the server's: the hub is told, and
// every other game has the clock as this one has it a loop later - and tells its own players
// (hear_setting).
void Game::clock_changed(u32 clock) {
    const cb::SetTime::Clock one = clock_state(clock);
    broadcast(cb::SetTime{static_cast<i64>(time_), {&one, 1}});
    attributes_changed();
    update_sky_brightness();
    const Clock& c = clocks_[clock];
    const ClockWord word{c.total_ticks, c.partial_tick, c.rate, c.paused, {}};
    tell_hub(Setting::kClock, {reinterpret_cast<const u8*>(&word), sizeof word}, Uuid{0, clock});
}

// What time it is here, and what weather: what world.json keeps of this game, handed to the hub,
// which writes the file (server/hub.cpp) with what the other games keep there and what is the
// server's own (server/shared.hpp) - and the maps' own files, which are this game's.
void Game::save_time() {
    if (!keeps_world()) return;
    write_counted();  // (the hub writes the scoreboard as it hears of this)
    auto state = std::make_unique<WorldState>();
    state->dimension = dimension_;
    state->game_time = static_cast<i64>(time_);
    for (u32 i = 0; i < clock_count(); ++i) state->clocks[i] = clocks_[i];
    state->weather = weather_;
    state->border = world_.border().settings();
    state->forced = forced_.all();
    state->trader = custom_spawners_.trader.visits;
    box_.send(kHub, MailKind::kWorld, {}, std::move(state));
    files_.retry();
    // (The maps are the server's - ServerLevel.getMapData: "this.getServer().getDataStorage()" -, which are written whatever a
    // level's noSave is; world.json is level.dat's.)
    save_maps();
    if (!writes_level()) return;  // ServerLevel.save: "if (noSave) return": what a level keeps beside its chunks
    save_poi();
    save_raids();
    save_portals();  // (with what the world knows of them: their count, where they led)
    save_fight();    // (how far the calling back of a dragon is: what changes it for good is written as it does)
}

// ---------------------------------------------------------------------------- the tick rate

// The tick rate is the server's: what a `/tick` command writes is written here at once - it acts
// in this loop, as ever - and the hub is told, which tells every other game (server/setting.hpp:
// kTickRate, and kPace for everything else). Each function below that a command runs says so once,
// when it has done its part, with what this game's players were told: the others' are told the same.
void Game::pace_changed(Pace::Told told) {
    Pace pace{};
    pace.scheduled_sprint_ticks = rate_.scheduled_sprint_ticks;
    pace.remaining_sprint_ticks = rate_.remaining_sprint_ticks;
    pace.frozen_ticks_to_run = rate_.frozen_ticks_to_run;
    pace.frozen = rate_.frozen;
    pace.previous_frozen = rate_.previous_frozen;
    pace.sprint_by = rate_.sprint_by;
    pace.told = told;
    tell_hub(Setting::kPace, {reinterpret_cast<const u8*>(&pace), sizeof pace});
}

// ServerTickRateManager.setTickRate: everyone is told (updateStateToClients).
void Game::set_tick_rate(float rate) {
    rate_.set_rate(rate);
    broadcast(cb::TickingState{rate_.rate, rate_.frozen});
    tell_hub(Setting::kTickRate, static_cast<i64>(std::bit_cast<u32>(rate_.rate)));
}

// setFrozen: everyone is told, whether it changed or not.
void Game::freeze(bool frozen) {
    rate_.frozen = frozen;
    broadcast(cb::TickingState{rate_.rate, rate_.frozen});
}
void Game::set_frozen(bool frozen) {
    freeze(frozen);
    pace_changed(Pace::kState);
}

// stepGameIfPaused: only a frozen game steps. A client counts the steps down by itself.
bool Game::step_game_if_paused(i32 ticks) {
    if (!rate_.frozen) return false;
    rate_.frozen_ticks_to_run = ticks;
    broadcast(cb::TickingStep{static_cast<u32>(ticks)});
    pace_changed(Pace::kStep);
    return true;
}

bool Game::stop_stepping() {
    if (rate_.frozen_ticks_to_run <= 0) return false;
    rate_.frozen_ticks_to_run = 0;
    broadcast(cb::TickingStep{0});
    pace_changed(Pace::kStep);
    return true;
}

bool Game::stop_sprinting(cmd::Invocation& by) {
    if (rate_.remaining_sprint_ticks <= 0) return false;
    finish_tick_sprint(&by);
    return true;
}

// requestGameToSprint: true if a sprint was under way (which this one takes the place of - and
// what "before" was is then the sprint, not frozen).
bool Game::request_game_to_sprint(i32 ticks) {
    const bool interrupted = rate_.remaining_sprint_ticks > 0;
    rate_.sprint_time_spent = 0;
    rate_.scheduled_sprint_ticks = ticks;
    rate_.remaining_sprint_ticks = ticks;
    rate_.previous_frozen = rate_.frozen;
    rate_.sprint_by = static_cast<u8>(owner_);
    freeze(false);
    pace_changed(Pace::kState);
    return interrupted;
}

// finishTickSprint: it is said how fast it was - by whoever ended it (`by`), to them and to the operators; of one that came to
// its end by the server (CommandSourceStack.sendSuccessAsServer), to its log and to the operators - and the game is frozen again
// if it was. (The game that was asked for the sprint comes here when its ticks are done, and what it says is how fast it was
// itself; the others stop sprinting when they hear.)
void Game::finish_tick_sprint(cmd::Invocation* by) {
    const i64 ticks = rate_.scheduled_sprint_ticks - rate_.remaining_sprint_ticks;
    const double ms = std::max(1.0, static_cast<double>(rate_.sprint_time_spent)) / static_cast<double>(base::kNsPerMs);
    const i32 per_second = static_cast<i32>(static_cast<double>(1000 * ticks) / ms);
    const std::string ms_per_tick =
        base::java_format_fixed(ticks == 0 ? static_cast<double>(rate_.ms_per_tick()) : ms / static_cast<double>(ticks), 2);
    rate_.scheduled_sprint_ticks = 0;
    rate_.sprint_time_spent = 0;
    const Text report = Text::translatable("commands.tick.sprint.report").arg(per_second).arg(ms_per_tick);
    if (by)
        by->success(report);
    else
        command_success(console_source(), report, true);
    rate_.remaining_sprint_ticks = 0;
    freeze(rate_.previous_frozen);
    pace_changed(Pace::kState);
}

// checkShouldSprintThisTick, asked at the top of a loop while a sprint is scheduled: a tick of
// it - or its end. Not while the tick before was one of a frozen game: a sprint asked of a frozen
// game from the console begins a tick later, after one tick at the usual pace.
bool Game::check_should_sprint_this_tick() {
    if (!rate_.run_game_elements) return false;
    if (UNLIKELY(rate_.sprint_by != owner_)) {  // another game's sprint: that one counts, and says when it is over
        rate_.sprint_tick_start = base::now_ns();
        return true;
    }
    if (rate_.remaining_sprint_ticks > 0) {
        rate_.sprint_tick_start = base::now_ns();
        --rate_.remaining_sprint_ticks;
        return true;
    }
    finish_tick_sprint(nullptr);
    return false;
}

// ---------------------------------------------------------------------------- suggestions

// handleCustomCommandSuggestions -> ServerCommandSuggestionsProvider.request: the question is
// kept; a later one from the same player takes its place, and the earlier is never answered.
void Game::on_command_suggestion(u32 pi, const sb::CommandSuggestion& c) {
    const u64 who = ents_.handle(pi);
    for (SuggestionRequest& r : suggestion_requests_) {
        if (r.player != who) continue;
        r.id = c.id;
        r.line = c.command;
        return;
    }
    suggestion_requests_.push_back({who, c.id, std::string(c.command)});
}

// tryProcessRequest, once a tick: the line is read as its player may, and what could stand at
// its end is sent back - also when that is nothing.
void Game::answer_suggestions() {
    cmd::Registry::Suggestions found;
    for (const SuggestionRequest& r : suggestion_requests_) {
        const u32 pi = ents_.resolve(r.player);
        if (pi >= players_.size()) continue;
        std::string_view line = r.line;
        const u32 slash = line.starts_with('/') ? 1 : 0;
        line.remove_prefix(slash);
        AskContext who{this, pi};
        // (A selector in it may ask the packs' conditions, of everybody there is, with every letter that is typed: as much as a
        // draw of the game's own.)
        const Tables::Line pays(*this, nullptr);
        commands_.suggest(line, players_[pi].level, &ask_server, &who, found);
        // A StringRange counts chars as Java does, and from the slash.
        const u32 start = found.texts.empty() ? 0 : slash + utf16_length(line.substr(0, found.start));
        const u32 length = utf16_length(line.substr(found.start, found.length));
        std::vector<std::vector<u8>> tips;  // (what an option of a selector asks for, and who a selector means)
        for (const std::string& key : found.tips) {
            base::ByteBuf tip;
            if (!key.empty()) text::Text::translatable(key).encode(tip);
            tips.emplace_back(tip.data, tip.data + tip.len);
        }
        send(pi, cb::CommandSuggestions{r.id, start, length, found.texts, tips});
    }
    suggestion_requests_.clear();
}

// What the arguments marked minecraft:ask_server offer. TimeCommand.suggestTimeMarker: the
// time markers of the clock the line is about that are meant for commands; suggestTimelines:
// the timelines that run on it.
//
// AttributeCommand: the modifiers of the attribute the line names, of the entity it names -
// "suggestResource(getAttributeModifierSuggestions(getSuggestedEntities(server, context, "target"), attribute))",
// where AttributeMap.getInstance makes the instance that is asked about: a line that was only typed
// leaves the entity with that attribute. An entity that is none, or has no such attribute,
// has nothing to add, and nothing is suggested.
void Game::ask_server(void* ctx, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
    const AskContext& who = *static_cast<const AskContext*>(ctx);
    if (asked.type == cmd::Type::kStopwatch || !asked.list.empty()) {
        if (Assorted::suggest(*who.game, who.player, asked, out)) return;
    }
    if (!asked.list.empty()) {
        if (!Packs::suggest(*who.game, asked.list, out)) Gate::suggest(*who.game, asked.list, out);
        return;
    }
    if (asked.type == cmd::Type::kFunction) return Packs::suggest_functions(*who.game, asked.typed, out);
    if (asked.type == cmd::Type::kDimension) {  // "server.levelKeys()"
        for (const u32 d : who.game->there_) out.emplace_back(kDimensions[d].name);
        return;
    }
    if (asked.type == cmd::Type::kStructure) {
        // SuggestionContext.suggestRegistryElements, of everything (ElementSuggestionType.ALL):
        // the tags behind a '#' - all of them for nothing typed, else what is typed behind its own
        // '#' - then the structures.
        if (asked.typed.empty() || asked.typed[0] == '#')
            cmd::each_tag("minecraft:worldgen/structure", [&](std::string_view tag) {
                if (cmd::suggests_resource(asked.typed.substr(asked.typed.empty() ? 0 : 1), tag))
                    out.push_back("#" + std::string(tag));
            });
        for (u32 structure = 0; structure < worldgen::structure_count(); ++structure)
            if (const std::string_view name = worldgen::structure_name(structure); cmd::suggests_resource(asked.typed, name))
                out.emplace_back(name);
        return;
    }
    if (asked.type == cmd::Type::kObjective || asked.type == cmd::Type::kTriggerObjective ||
        asked.type == cmd::Type::kScoreHolder || asked.type == cmd::Type::kScoreHolders) {
        return Scores::suggest(*who.game, who.player, asked, out);
    }
    if (asked.type == cmd::Type::kAdvancement) {  // suggestRegistryElements(ELEMENTS)
        for (const u16 a : advancement::all())
            if (cmd::suggests_resource(asked.typed, advancement::id(a))) out.emplace_back(advancement::id(a));
        return;
    }
    if (asked.type == cmd::Type::kCriterion) {
        // AdvancementCommands: "SuggestionContext.suggest(ResourceArgument.getAdvancement(context, "advancement").value()
        // .criteria().keySet(), builder)" - which throws for one that there is not: nothing is suggested.
        for (const cmd::Parsed::Step& s : asked.steps) {
            const u32 a =
                s.has_value && s.value.type == cmd::Type::kAdvancement ? advancement::find(s.value.text) : advancement::kNone;
            if (a == advancement::kNone) continue;
            const advancement::Range r = advancement::criteria(a);
            for (u32 c = r.first; c < r.first + r.count; ++c)
                if (cmd::suggests_word(asked.typed, advancement::criterion_name(c)))
                    out.emplace_back(advancement::criterion_name(c));
        }
        return;
    }
    if (asked.type == cmd::Type::kStorage) {  // StorageDataAccessor.SUGGEST_STORAGE: suggestResource(getGlobalTags(c).keys(), p)
        for (std::string& id : static_cast<const AskContext*>(ctx)->game->shared_.storages().keys())
            if (cmd::suggests_resource(asked.typed, id)) out.push_back(std::move(id));
        return;
    }
    if (asked.type == cmd::Type::kTests) {
        // TestCommand.suggestTestInstanceIds: held against what is typed as they are called, and minecraft's shown without that.
        for (const TestInstance& t : all_tests())
            if (cmd::suggests_resource(asked.typed, t.id)) out.push_back(t.id.starts_with("minecraft:") ? t.id.substr(10) : t.id);
        return;
    }
    if (asked.type == cmd::Type::kFeature || asked.type == cmd::Type::kTemplatePool || asked.type == cmd::Type::kStructureKey ||
        asked.type == cmd::Type::kTemplate)
        return Land::suggest(asked, static_cast<const AskContext*>(ctx)->game->shared_.templates(), out);
    if (asked.type == cmd::Type::kBossBar) return static_cast<const AskContext*>(ctx)->game->suggest_bars(asked.typed, out);
    if (asked.type == cmd::Type::kTeam) {  // SuggestionContext.allTeams
        const TeamView& teams = *static_cast<const AskContext*>(ctx)->game->teams_.view;
        for (usize t = 1; t < teams.teams.size(); ++t) out.push_back(teams.teams[t].name);
        return;
    }
    if (asked.type == cmd::Type::kRecipe) {  // RecipeCommand.SUGGEST_LEARNABLE_RECIPE: "!r.isSpecial()"
        for (const RecipeNumber recipe : learnable_recipes())
            if (const std::string_view id = recipe_id(recipe); cmd::suggests_resource(asked.typed, id)) out.emplace_back(id);
        return;
    }
    if (asked.type == cmd::Type::kAttributeModifier) {
        Game& g = *who.game;
        const cmd::Value* target = nullptr;
        i32 a = -1;
        for (const cmd::Parsed::Step& s : asked.steps) {
            if (s.has_value && s.value.type == cmd::Type::kEntity) target = &s.value;
            if (s.has_value && s.value.type == cmd::Type::kAttribute) a = s.value.integer;
        }
        if (!target || a < 0) return;
        std::vector<u32> slots;
        g.select(target->selector, g.source_of(who.player), false, slots);
        if (slots.size() != 1) return;
        const u32 slot = slots[0], row = g.ents_.by_slot(slot);
        if (!g.ents_.attrs.has(slot, static_cast<u32>(a))) return;
        g.change_attribute(row, static_cast<u32>(a), [a](entity::Attributes& at, u32 s) { at.touch(s, static_cast<u32>(a)); });
        g.ents_.attrs.each_modifier(slot, static_cast<u32>(a), false, [&](std::string_view id, double, u32) {
            if (cmd::suggests_resource(asked.typed, id)) out.emplace_back(id);
        });
        return;
    }
    // TimeCommand.ClockGetter.getClockForSuggestions: the source's dimension's - this game's.
    u32 clock = default_clock(static_cast<const AskContext*>(ctx)->game->dim_.type);
    for (const cmd::Parsed::Step& s : asked.steps)
        if (s.has_value && s.value.type == cmd::Type::kClock) clock = static_cast<u32>(s.value.integer);
    if (clock == ~0u) return;
    if (asked.type == cmd::Type::kTimeMarker) {
        MarkerRef m;
        for (u32 i = 0; i < marker_count(); ++i)
            if (marker_of_clock(i, clock, m) && m.show_in_commands && cmd::suggests_resource(asked.typed, m.name))
                out.emplace_back(m.name);
    } else if (asked.type == cmd::Type::kTimeline) {
        for (u32 t = 0; t < timeline_count(); ++t)
            if (reg::timeline::has(t) && timeline_clock(t) == clock && cmd::suggests_resource(asked.typed, timeline_name(t)))
                out.emplace_back(timeline_name(t));
    }
}

}  // namespace server
