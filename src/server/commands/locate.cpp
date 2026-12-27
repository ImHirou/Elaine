// SPDX-License-Identifier: GPL-3.0-or-later
// `/locate structure`, `/locate biome` and `/locate poi`: LocateCommand of the 26.3 jar, and what it asks -
// ChunkGenerator.findNearestMapStructure and BiomeSource.findClosestBiome3d, which are worldgen's (worldgen/locate.hpp), and the
// points of interest (world/poi.hpp), which answer there and then.
//
// Vanilla searches on the server's thread and answers when it has searched; a rare structure is
// seconds of a server that stands still. Here a search is a record that goes to a worker, a few
// milliseconds of it at a time, and the source is answered in the tick the last of it comes back:
// the same words, some ticks later. One search is out at a time and the others wait their turn, as
// they would in vanilla - so the answers come in the order of the questions, and whoever asks a
// hundred times has one worker busy, not all of them.
#include <algorithm>
#include <cmath>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/game.hpp"
#include "text/text.hpp"

namespace server {

using proto::BlockPos;
using text::Color;
using text::Text;

struct Game::Locating {
    Game* game;
    cmd::Source source;  // as it was when it asked
    std::string name;    // ResourceOrTagKeyArgument.Result.asPrintable: "minecraft:igloo", "#minecraft:village"
    bool tag;
    worldgen::Search search;
    std::unique_ptr<worldgen::BiomeSearch> biomes;  // it is a biome that is looked for: this, and not `search`
    u64 began_ns;
    bool forked = false;         // one of several that a line has forked into: that there is none is told to nobody
    MapWork* map = nullptr;      // not a command's: a container's map, and nobody is told in words
    LocatedFor found = nullptr;  // ...nor this: an entity's (a dolphin that was given a fish), `who`
    entity::Handle who = 0;
};

Game::LocatingList::LocatingList() = default;
Game::LocatingList::~LocatingList() = default;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// Identifier.toString of a name of the default namespace.
std::string minecraft(std::string_view path) {
    std::string id = "minecraft:";
    id += path;
    return id;
}

// LocateCommand.showLocateResult, the last of it: the place in brackets, green; a click on it writes a /tp there. `y`: its
// height, or "~" where that is not known.
Text located_at(std::string_view key, const std::string& name, i32 at_x, const std::string& y, i32 at_z, i32 distance) {
    const std::string x = std::to_string(at_x), z = std::to_string(at_z);
    Text coordinates = tr("chat.square_brackets").arg(tr("chat.coordinates").arg(at_x).arg(y).arg(at_z));
    coordinates.color(Color::kGreen)
        .suggest_command("/tp @s " + x + " " + y + " " + z)
        .hover_text(tr("chat.coordinates.tooltip"));
    return tr(key).arg(name).arg(std::move(coordinates)).arg(distance);
}
// "Mth.floor(Mth.sqrt(v))"
i32 root(float v) { return proto::floor_int(static_cast<double>(static_cast<float>(std::sqrt(static_cast<double>(v))))); }

// ...where the height is not told: how far off it is, is "Mth.floor(dist(x1, z1, x2, z2))": over the ground, the squares summed
// as ints (which wrap) and the root taken of a float.
Text located(std::string_view key, const std::string& name, i32 from_x, i32 from_z, i32 at_x, i32 at_z, i32& distance) {
    const u32 dx = static_cast<u32>(at_x) - static_cast<u32>(from_x), dz = static_cast<u32>(at_z) - static_cast<u32>(from_z);
    distance = root(static_cast<float>(static_cast<i32>(dx * dx + dz * dz)));
    return located_at(key, name, at_x, "~", at_z, distance);
}
// ...and where it is (a biome's): "Mth.floor(Mth.sqrt((float)sourcePos.distSqr(foundPos)))".
Text located_high(std::string_view key, const std::string& name, const i32 (&from)[3], const i32 (&at)[3], i32& distance) {
    double squared = 0;
    for (u32 a = 0; a < 3; ++a) squared += (static_cast<double>(at[a]) - from[a]) * (static_cast<double>(at[a]) - from[a]);
    distance = root(static_cast<float>(squared));
    return located_at(key, name, at[0], std::to_string(at[1]), at[2], distance);
}

// (`execute positioned` takes any three numbers: held to where every place a search may come to is an int still)
constexpr i32 kFarthest = 2'000'000'000;

}  // namespace

// LocateCommand.locateStructure. `id` is the identifier in full, as the argument read it.
i32 Game::locate_structure(cmd::Invocation& in, std::string_view id, bool tag) {
    std::string printable = tag ? "#" : "";
    printable += id;
    auto asked = std::make_unique<Locating>();
    // getHolders: the structure of that name, or the structures of the tag - if the registry has one.
    bool known = false;
    if (id.starts_with("minecraft:")) {
        const std::string_view path = id.substr(10);
        if (tag) {
            known = worldgen::structure_tag(path, asked->search.wanted);
        } else if (const u32 structure = worldgen::find_structure(path); structure != ~0u) {
            asked->search.wanted.push_back(static_cast<u16>(structure));
            known = true;
        }
    }
    if (!known) return in.fail(tr("commands.locate.structure.invalid").arg(printable));
    // A world whose generator starts no structures has none to find ("if (!generateStructures) return null",
    // and a generator without placements): the search is over before it is begun.
    if (!noise_generator_ || !noise_generator_->has_starts() || locating_.stopped)
        return in.fail(tr("commands.locate.structure.not_found").arg(printable));
    asked->game = this;
    asked->source = in.source;
    asked->forked = in.forked;
    asked->name = std::move(printable);
    asked->tag = tag;
    // "BlockPos.containing(source.getPosition())"
    asked->search.x = std::clamp(proto::floor_int(in.source.x), -kFarthest, kFarthest);
    asked->search.y = proto::floor_int(in.source.y);
    asked->search.z = std::clamp(proto::floor_int(in.source.z), -kFarthest, kFarthest);
    asked->began_ns = base::now_ns();
    if (UNLIKELY(in.wanted || in.traced)) {
        while (!asked->search.done) noise_generator_->locate(asked->search);
        if (!asked->search.found) return in.fail(tr("commands.locate.structure.not_found").arg(asked->name));
        return answer_locating(*asked);
    }
    locating_.waiting.push_back(std::move(asked));
    if (!locating_.out) send_locating();
    return 1;  // (how far off it is nobody knows yet, and nobody asks: Invocation::wanted, traced)
}

// LocateCommand.locateBiome. `wanted`: a biome, or those of a tag, a bit each; `id`: as it was asked for.
i32 Game::locate_biome(cmd::Invocation& in, std::string_view id, bool tag, const u64 (&wanted)[2]) {
    std::string printable = tag ? "#" : "";
    printable += id;
    // "BlockPos.containing(source.getPosition())"
    const i32 from[3] = {std::clamp(proto::floor_int(in.source.x), -kFarthest, kFarthest), proto::floor_int(in.source.y),
                         std::clamp(proto::floor_int(in.source.z), -kFarthest, kFarthest)};
    if (!noise_generator_) {
        // FixedBiomeSource.findClosestBiome3d: a flat world has one biome, and that is right here - "Mth.clamp(origin.getY(),
        // level.getMinY() + 1, level.getMaxY() + 1)".
        const u16 biome = own_biome();
        if (!(wanted[biome >> 6] >> (biome & 63) & 1)) return in.fail(tr("commands.locate.biome.not_found").arg(printable));
        const i32 at[3] = {from[0], std::clamp(from[1], world_.min_y() + 1, world_.max_y() + 1), from[2]};
        i32 distance = 0;
        in.success(
            located_high("commands.locate.biome.success",
                         tag ? printable + " (" + std::string(world::biome_name(biome)) + ")" : printable, from, at, distance),
            false);
        return distance;
    }
    if (locating_.stopped) return in.fail(tr("commands.locate.biome.not_found").arg(printable));
    auto asked = std::make_unique<Locating>();
    asked->game = this;
    asked->source = in.source;
    asked->forked = in.forked;
    asked->name = std::move(printable);
    asked->tag = tag;
    asked->biomes = std::make_unique<worldgen::BiomeSearch>();
    asked->biomes->x = from[0], asked->biomes->y = from[1], asked->biomes->z = from[2];
    asked->biomes->wanted[0] = wanted[0], asked->biomes->wanted[1] = wanted[1];
    asked->began_ns = base::now_ns();
    if (UNLIKELY(in.wanted || in.traced)) {  // (as of a structure: at once)
        while (!asked->biomes->done) noise_generator_->locate_biome(*asked->biomes);
        if (!asked->biomes->found) return in.fail(tr("commands.locate.biome.not_found").arg(asked->name));
        return answer_locating(*asked);
    }
    locating_.waiting.push_back(std::move(asked));
    if (!locating_.out) send_locating();
    return 1;
}

// LocateCommand.locatePoi: the nearest within 256 blocks of one of `types`, held by anybody or not. `id`: as it was asked for.
// What it returns is how far off that is. (The index knows of chunks that are not in the world too, as vanilla's files do.)
i32 Game::locate_poi(cmd::Invocation& in, std::string_view id, bool tag, u32 types) {
    namespace poi = world::poi;
    const std::string name = (tag ? "#" : "") + std::string(id);
    // "BlockPos.containing(source.getPosition())": `execute positioned` takes any three numbers, and nothing is out there
    const BlockPos from{proto::floor_int(in.source.x), proto::floor_int(in.source.y), proto::floor_int(in.source.z)};
    std::optional<poi::Record> found;
    if (constexpr i32 kFarthest = 30'000'512;
        std::abs(static_cast<i64>(from.x)) < kFarthest && std::abs(static_cast<i64>(from.z)) < kFarthest)
        found = poi_.find_closest(types, from, 256, poi::Occupancy::kAny);
    if (!found) return in.fail(tr("commands.locate.poi.not_found").arg(name));
    i32 distance = 0;
    in.success(located("commands.locate.poi.success", tag ? name + " (" + poi::kNames[found->type] + ")" : name, from.x, from.z,
                       found->pos.x, found->pos.z, distance),
               false);
    return distance;
}

// The search that is first in line goes to a worker.
void Game::send_locating() {
    locating_.out = true;
    workers_.submit({&locate_work, &locate_done, this, locating_.waiting.front().get(), 0, 0, 0, 0}, 2);
    workers_.kick();
}

void Game::locate_work(base::Task& t) {
    Locating& l = *static_cast<Locating*>(t.data);
    // A few milliseconds of it: a ring near the source is one chunk of a set, a ring far out
    // hundreds. (The clock decides how the steps fall to tasks, not what they find.)
    const u64 until = base::now_ns() + 5'000'000;
    if (l.biomes) {
        do {
            l.game->noise_generator_->locate_biome(*l.biomes);
        } while (!l.biomes->done && base::now_ns() < until);
        return;
    }
    do {
        l.game->noise_generator_->locate(l.search);
    } while (!l.search.done && base::now_ns() < until);
}

void Game::locate_done(base::Task& t) {
    Game& g = *static_cast<Game*>(t.ctx);
    Locating& l = *static_cast<Locating*>(t.data);
    g.locating_.out = false;
    if (g.locating_.stopped) return;  // the server is closing: nobody is told
    if (l.biomes ? !l.biomes->done : !l.search.done) {
        g.send_locating();
        return;
    }
    if (l.map) {  // (what it found may ask for the next search: it is no longer the first in line then)
        MapWork* const work = l.map;
        worldgen::Search search = std::move(l.search);
        g.locating_.waiting.erase(g.locating_.waiting.begin());
        g.map_located(*work, search);
    } else if (l.found) {
        const std::unique_ptr<Locating> done = std::move(g.locating_.waiting.front());
        g.locating_.waiting.erase(g.locating_.waiting.begin());
        done->found(g, done->who, done->search);
    } else {
        g.answer_locating(l);
        g.locating_.waiting.erase(g.locating_.waiting.begin());
    }
    if (!g.locating_.waiting.empty() && !g.locating_.out) g.send_locating();
}

// ExplorationMapFunction's search, by the queue the commands' searches wait in: `search` is what the
// map asks, and Game::map_located is told what came of it.
void Game::queue_map_search(MapWork& work, worldgen::Search&& search) {
    auto asked = std::make_unique<Locating>();
    asked->game = this;
    asked->search = std::move(search);
    asked->began_ns = base::now_ns();
    asked->map = &work;
    locating_.waiting.push_back(std::move(asked));
    if (!locating_.out) send_locating();
}

// ServerLevel.findNearestMapStructure for an entity, by the same queue: `found` is told what came of it, and whose it was - who
// may be gone by then. False: this world starts no structures ("if (!generateStructures) return null"), and nobody is told.
bool Game::queue_search_for(entity::Handle who, worldgen::Search&& search, LocatedFor found) {
    if (!noise_generator_ || !noise_generator_->has_starts() || locating_.stopped) return false;
    auto asked = std::make_unique<Locating>();
    asked->game = this;
    asked->search = std::move(search);
    asked->began_ns = base::now_ns();
    asked->who = who, asked->found = found;
    locating_.waiting.push_back(std::move(asked));
    if (!locating_.out) send_locating();
    return true;
}

// A filling that is given up while its search waits: the search goes with it (unless a worker has it -
// then it is the first in line, and comes back to nobody).
// True: a worker has one of them still.
bool Game::forget_map_searches(MapWork& work) {
    for (usize i = locating_.waiting.size(); i-- > (locating_.out ? 1u : 0u);)
        if (locating_.waiting[i]->map == &work)
            locating_.waiting.erase(locating_.waiting.begin() + static_cast<std::ptrdiff_t>(i));
    return locating_.out && !locating_.waiting.empty() && locating_.waiting.front()->map == &work;
}

// LocateCommand.showLocateResult, or ERROR_STRUCTURE_NOT_FOUND, ERROR_BIOME_NOT_FOUND. How far off it is; nought where there is
// none.
i32 Game::answer_locating(const Locating& l) {
    const auto took = [&](const std::string& name) {
        LOG_INFO("Locating element %s took %llu ms", name.c_str(),
                 static_cast<unsigned long long>((base::now_ns() - l.began_ns) / 1'000'000));
    };
    if (l.biomes) {
        const worldgen::BiomeSearch& b = *l.biomes;
        if (!b.found) {
            if (!l.forked) command_failure(l.source, tr("commands.locate.biome.not_found").arg(l.name));
            return 0;
        }
        const std::string which = l.tag ? l.name + " (" + std::string(world::biome_name(b.biome)) + ")" : l.name;
        i32 off = 0;
        command_success(l.source, located_high("commands.locate.biome.success", which, {b.x, b.y, b.z}, b.at, off), false);
        took(which);
        return off;
    }
    const worldgen::Search& s = l.search;
    if (!s.found) {
        if (!l.forked) command_failure(l.source, tr("commands.locate.structure.not_found").arg(l.name));
        return 0;
    }
    // What was found: the structure asked for, or the tag with the one of it that was found.
    const std::string found = minecraft(worldgen::structure_name(s.structure));
    const std::string name = l.tag ? l.name + " (" + found + ")" : l.name;
    i32 distance = 0;
    command_success(l.source, located("commands.locate.structure.success", name, s.x, s.z, s.at[0], s.at[2], distance), false);
    took(name);
    return distance;
}

// The server is closing: what is asked is not answered, and what is out is waited for.
// The server stops: whoever waits for a place is told that nobody looks for it any more, while it can be told - by another game
// too.
void Game::stop_telling_places() {
    locating_.stopped = true;
    for (const std::unique_ptr<Locating>& l : locating_.waiting)
        if (!l->map && !l->found) not_done(l->source, (l->biomes ? "locate biome " : "locate structure ") + l->name);
}

void Game::stop_locating() {
    locating_.stopped = true;
    while (locating_.out) workers_.drain();
    locating_.waiting.clear();
}

}  // namespace server
