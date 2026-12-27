// SPDX-License-Identifier: GPL-3.0-or-later
// /spreadplayers: SpreadPlayersCommand (26.3). Where everybody goes is server/commands/spread.hpp's to find; here is the world
// it is found in, and who is sent there.
//
// The line is run by the game of its level, for all it names wherever they are: they are read (Game::selectors_of), not acted
// on by the games that have them. Who is in this dimension is put there at once; anybody else by a line of the server's own,
// "tp <uuid> x y z", which is how anybody is sent into another dimension.
//
// **Ground that is not in the world.** Vanilla loads or makes each chunk it asks a block of, and stands still for it: seconds,
// or for ever over an ocean, where each of ten thousand rounds asks for chunks nobody has seen. Here a line that finds all its
// chunks there is done where it is typed, and its result is what vanilla's is. One that does not asks for them (as many at once
// as the workers have use for) and waits: the tick goes on, everybody is sent when all of them have a place - whose ground is
// looked at once more by then -, and the source is told. So whoever ran it hears nothing yet, and a command block, `execute
// store` count it as none. Nor do all of these lines together, those that are begun and those that wait, take more of a tick than
// kNsATick, however many they are for.
#include "server/commands/spread.hpp"

#include <bit>
#include <cstdio>

#include "base/clock.hpp"
#include "base/java_number.hpp"
#include "item/food.hpp"
#include "server/commands/assorted.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

namespace {

// What all these lines together may have of a tick, by the clock. A slice of it is so many steps of one line (a position measured
// against another takes four to eight nanoseconds: kSlice is some hundred microseconds), and a row of its positions at the least.
constexpr u64 kNsATick = 2 * base::kNsPerMs;
constexpr u64 kSlice = 20'000;
constexpr usize kMostSpreads = 16;  // that wait at once, in one dimension
constexpr u32 kAskedAtOnce = 64;    // chunks that are on their way for one of them
constexpr u64 kWaitsMs = 60'000;    // ...and then the space is as good as too small
constexpr i32 kFar = 30'000'000;    // nobody is sent beyond that (Game::teleport)

Text tr(std::string_view key) { return Text::translatable(key); }

}  // namespace

struct Game::Assorted::Scatter {
    struct Target {
        Uuid uuid{};
        u32 slot = 0;
        u8 game = 0;
        u32 position = 0;
    };
    cmd::Source source;
    std::string line;
    std::vector<Target> targets;
    Spread spread;
    i32 max_height;
    bool teams;
    float x, z;
    u64 until_ms = 0;
    u32 asked = 0;  // chunks, so far
    bool waited = false;
    bool idle = false;    // it waits for chunks, in this tick (tend_spreads)
    bool forked = false;  // (Invocation::forked: that there is no room is told to nobody then, later as well)

    // How many chunks it may have made: vanilla has no bound, and over an ocean makes them until somebody stops the server.
    u32 most() const { return 1024 + 8 * spread.size(); }

    static double next(Game& g) { return static_cast<double>(g.random() >> 11) * 0x1.0p-53; }  // RandomSource.nextDouble

    // Position.getSpawnY and isSafe. False: its chunk is not there.
    bool ground(Game& g, const Spread::Position& p, Landing& out) const {
        const world::Dimension& w = g.world_;
        const i32 x_ = proto::floor_int(p.x), z_ = proto::floor_int(p.z);
        // (Level.isInValidBounds ends some three and a half million blocks further out: beyond it is air to vanilla, too.)
        if (x_ < -kFar || x_ >= kFar || z_ < -kFar || z_ >= kFar) {
            out = {java_add(max_height, 1), false};
            return true;
        }
        const world::Chunk* const c = w.find(x_ >> 4, z_ >> 4);
        if (!c) return false;
        const i32 bottom = w.min_y();
        const i32 top = c->filled_sections ? bottom + 16 * (32 - std::countl_zero(c->filled_sections)) - 1 : bottom - 1;
        const auto at = [&](i32 y) {
            const u32 up = static_cast<u32>(y - bottom);
            return c->sections[up >> 4].get(world::Section::index(static_cast<u32>(x_ & 15), up & 15, static_cast<u32>(z_ & 15)));
        };
        const auto air = [&](i32 y) { return y < bottom || y > top || world::is_air(at(y)); };
        // "!state.liquid() && state.is(BlockTags.ENTITIES_CAN_TELEPORT_TO)": no liquid is in that tag.
        const auto stands = [&](i32 y) { return y >= bottom && y <= top && item::teleports_onto(world::block_of(at(y))); };
        out = landing(max_height, bottom, top, air, stands);
        return true;
    }

    // On with it, for a slice. kMore: another.
    Spread::Step slice(Game& g, Waits& w) {
        const u64 began = base::now_ns();
        const auto under = [&](const Spread::Position& p, Landing& out) { return ground(g, p, out); };
        Spread::Step step = spread.run(std::max(kSlice, spread.every()), [&] { return next(g); }, under);
        // (One that has waited looks once more, for as many as it sends: that is less than sending them is.)
        if (step == Spread::kDone && waited && !spread.look_again(under)) step = Spread::kMore;
        if (step == Spread::kWaits) step = ask(g);
        w.spent_ns += base::now_ns() - began;
        return step;
    }

    // kWaits: for chunks, which are asked for. kFailed: that would be more than one line may have.
    Spread::Step ask(Game& g) {
        // Of it and of those behind it: where they lie now they stay, unless there is nothing to stand on.
        u32 coming = 0;
        for (u32 i = spread.waits_for(); i < spread.size() && coming < kAskedAtOnce; ++i) {
            if (spread.known(i)) continue;
            const Spread::Position& p = spread.positions()[i];
            const i32 cx = proto::floor_int(p.x) >> 4, cz = proto::floor_int(p.z) >> 4;
            if (std::max(std::abs(cx), std::abs(cz)) > kFar >> 4 || g.world_.find(cx, cz)) continue;
            ++coming;
            if (g.world_.loading(cx, cz)) continue;
            if (asked++ >= most()) return Spread::kFailed;
            g.world_.request(cx, cz);
        }
        return Spread::kWaits;
    }

    // setPlayerPositions, and what is said behind it.
    Text placed(Game& g) const {
        const cmd::Source server = [&] {
            cmd::Source s = g.console_source();
            s.silent = true;
            return s;
        }();
        double all = 0;
        for (const Target& t : targets) {
            const Spread::Position& p = spread.positions()[t.position];
            const double x_ = static_cast<double>(proto::floor_int(p.x)) + 0.5,
                         z_ = static_cast<double>(proto::floor_int(p.z)) + 0.5;
            const double y = static_cast<double>(spread.y(t.position));
            all = all + spread.nearest(t.position);
            // Entity.teleportTo(level, x, y, z, Set.of(), yRot, xRot, true): it stands still there.
            u32 row = g.ents_.by_slot(t.slot);
            if (t.game != g.dimension_ || row == kNone || g.ents_.uuid[row] != t.uuid) row = g.entity_with(t.uuid);
            if (row != kNone) {
                const double still[3] = {0, 0, 0};
                g.teleport(row, x_, y, z_, 0, g.ents_.yaw[row], g.ents_.pitch[row], true, still);
                continue;
            }
            // (Every number with its point: a whole one means the middle of its block. Without a turn it keeps the one it has.)
            char where[512];
            std::snprintf(where, sizeof where, " %.1f %.1f %.1f", x_, y, z_);
            g.do_command(server, "tp " + text::uuid_string(t.uuid) + where, server.level);
        }
        const double distance = targets.size() < 2 ? 0.0 : all / static_cast<double>(targets.size());
        return tr(teams ? "commands.spreadplayers.success.teams" : "commands.spreadplayers.success.entities")
            .arg(spread.size())
            .arg(x)
            .arg(z)
            .arg(base::java_format_fixed(distance, 2));
    }
    Text failed() const {
        return tr(teams ? "commands.spreadplayers.failed.teams" : "commands.spreadplayers.failed.entities")
            .arg(spread.size())
            .arg(x)
            .arg(z)
            .arg(base::java_format_fixed(spread.min_distance(), 2));
    }
};

Game::Assorted::Waits::Waits() = default;
Game::Assorted::Waits::~Waits() = default;

bool Game::Assorted::Waits::may_spread(const Game& g) {
    if (tick != g.tick_) tick = g.tick_, spent_ns = 0;
    return spent_ns < kNsATick;
}

i32 Game::Assorted::spread(Invocation& in) {
    Game& g = in.game;
    Waits& w = waits(g);  // (before anything is worked out: a block that says this every tick is told no for nothing)
    if (w.spreads.size() >= kMostSpreads) return in.fail(Text::literal("Too many lines wait for places to spread somebody to"));
    // Vec2Argument.getVec2: "new Vec2((float) vec3.x, (float) vec3.z)"
    const cmd::Coordinates& center = in.value("center")->coords;
    const float x = static_cast<float>(center.c[0].relative ? center.c[0].value + in.source.x : center.c[0].value);
    const float z = static_cast<float>(center.c[2].relative ? center.c[2].value + in.source.z : center.c[2].value);
    const float distance = static_cast<float>(in.number("spreadDistance")), range = static_cast<float>(in.number("maxRange"));
    const i32 max_height = in.integer("maxHeight", g.world_.max_y() + 1);
    const bool teams = in.boolean("respectTeams");
    std::vector<cmd::Named> named;
    if (!whom(in, "targets", named)) return 0;
    if (max_height < g.world_.min_y())
        return in.fail(tr("commands.spreadplayers.failed.invalid.height").arg(max_height).arg(g.world_.min_y()));

    // getNumberOfTeams, and which position is whose: one for each, or one for a team - those of none, and whoever is no player,
    // are one (getTeam: null).
    std::vector<Scatter::Target> targets;
    targets.reserve(named.size());
    std::vector<std::string_view> seen;
    for (const cmd::Named& n : named) {
        u32 position = static_cast<u32>(targets.size());
        if (teams) {
            const std::string_view team = n.player ? g.team_name(g.team_of_player(n.name)) : std::string_view();
            position = static_cast<u32>(std::find(seen.begin(), seen.end(), team) - seen.begin());
            if (position == seen.size()) seen.push_back(team);
        }
        targets.push_back({n.uuid, n.slot, n.game, position});
    }
    const u32 count = static_cast<u32>(teams ? seen.size() : targets.size());
    auto s = std::make_unique<Scatter>(Scatter{in.source, std::string(in.input), std::move(targets),
                                               Spread(count, x, z, distance, range, [&] { return Scatter::next(g); }), max_height,
                                               teams, x, z});
    Spread::Step step = Spread::kMore;
    while (step == Spread::kMore && w.may_spread(g)) step = s->slice(g, w);
    if (step == Spread::kDone) {
        in.success(s->placed(g));
        return static_cast<i32>(count);
    }
    if (step == Spread::kFailed) return in.fail(s->failed());
    s->until_ms = g.tick_ms_ + kWaitsMs;
    s->waited = true, s->forked = in.forked;
    s->source = g.for_later(in.source, true);
    w.spreads.push_back(std::move(s));
    in.failed = true;  // (what it comes to nobody knows yet: counted as none, as every line that waits)
    return 0;
}

// A slice for each in turn, until the tick's time for them is over or all of them wait; the next tick begins with who comes next.
void Game::Assorted::tend_spreads(Game& g, Waits& w) {
    for (const std::unique_ptr<Scatter>& s : w.spreads) s->idle = false;
    for (usize idle = 0; idle < w.spreads.size() && w.may_spread(g);) {
        if (w.next >= w.spreads.size()) w.next = 0;
        Scatter& at = *w.spreads[w.next];
        if (at.idle) {
            ++idle, ++w.next;
            continue;
        }
        idle = 0;
        const Spread::Step step = at.slice(g, w);
        if (step == Spread::kDone || step == Spread::kFailed) {
            finish_spread(g, w, w.next, step == Spread::kDone);
            continue;
        }
        at.idle = step == Spread::kWaits;
        ++w.next;
    }
    for (usize i = 0; i < w.spreads.size();)
        if (g.tick_ms_ >= w.spreads[i]->until_ms)
            finish_spread(g, w, i, false);
        else
            ++i;
}

void Game::Assorted::finish_spread(Game& g, Waits& w, usize i, bool done) {
    const std::unique_ptr<Scatter> s = std::move(w.spreads[i]);
    w.spreads.erase(w.spreads.begin() + static_cast<std::ptrdiff_t>(i));
    if (done || !s->forked) answer(g, s->source, done ? s->placed(g) : s->failed(), done, true);
}

void Game::Assorted::stop_spreads(Game& g, Waits& w) {
    for (const std::unique_ptr<Scatter>& s : w.spreads) g.not_done(s->source, s->line);
    w.spreads.clear();
}

}  // namespace server
