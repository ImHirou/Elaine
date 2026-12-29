// SPDX-License-Identifier: GPL-3.0-or-later
#include <yyjson.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <utility>

#include "base/log.hpp"
#include "server/save/files.hpp"
#include "server/save/import.hpp"
#include "server/save/world_info.hpp"
#include "world/block.hpp"
#include "world/older.hpp"
#include "world/store.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/random.hpp"
#include "worldgen/terrain.hpp"

namespace server {

namespace {

// WorldOptions.randomSeed(): any 64 bits.
i64 random_seed() {
    std::random_device device;
    return static_cast<i64>(static_cast<u64>(device()) << 32 | device());
}

// What generates a world that is made new, as far as this server says it in its own words. (What `level-type` comes to was found
// as the packs were read, for it may be a pack's: server/packs/made_with.hpp.)
void new_generator(const Settings& s, WorldInfo& out) {
    // (WorldPresets: every preset of the jar's has the nether and the end of a normal world beside its overworld.)
    out.nether_and_end = s.generate_nether_and_end;
    out.generate_structures = s.generate_structures;
    const base::Bits structures = s.generate_structures ? worldgen::own_structures() : base::Bits();
    if (out.begins_flat.value_or(s.preset() ==
                                 "minecraft:flat")) {  // (as WorldInfo begins; the structures are its nether's and its end's)
        if (out.nether_and_end) out.structures = structures;
        return;
    }
    out.flat = false;
    out.noise = true;
    out.sea_level = worldgen::settings::kPresets[worldgen::settings::preset::kOverworld].sea_level;
    out.structures = structures;
}
// ...and in a word for the log, whoever says it: "flat", "noise" or "void".
const char* made_of(const WorldInfo& world) {
    return world.is_flat() ? "flat" : world.has_terrain(kDimensions[kOverworldDimension]) ? "noise" : "void";
}

// `seeded`: whether the file names the world's seed (one written before worlds had seeds does not).
bool read_meta(const std::string& path, WorldInfo& out, bool& seeded, std::string& err) {
    yyjson_doc* doc = yyjson_read_file(path.c_str(), 0, nullptr, nullptr);
    if (!doc) {
        err = path + " cannot be read";
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc);
    const i64 format = yyjson_get_sint(yyjson_obj_get(root, "format"));
    const i64 version = yyjson_get_sint(yyjson_obj_get(root, "data_version"));
    bool ok = true;
    if (format < kWorldFormat || format > kWorldFormatWithDimensions) {
        err = path + ": a world of format " + std::to_string(format) + ", this server reads " + std::to_string(kWorldFormat) +
              " to " + std::to_string(kWorldFormatWithDimensions);
        ok = false;
    } else if (const world::older::Numbers* old = nullptr;
               version < 0 || version > INT32_MAX || !world::older::numbers_of(static_cast<i32>(version), old)) {
        // Chunks hold the numbers of block states, biomes and items that a version has.
        err = path + ": the world was saved by data version " + std::to_string(version) + ", this server is " +
              std::to_string(proto::gen::kWorldVersion) + " (" + std::string(proto::gen::kVersionName) + ") and " +
              (version > proto::gen::kWorldVersion
                   ? "reads no newer one: what an older server would make of its files nobody could mend"
                   : "does not know that one");
        ok = false;
    } else {
        out.of_older_version = old != nullptr;
    }
    if (ok) {
        yyjson_val* seed = yyjson_obj_get(root, "seed");
        seeded = yyjson_is_int(seed);
        if (seeded) out.seed = yyjson_get_sint(seed);
        yyjson_val* gen = yyjson_obj_get(root, "generator");
        const char* type = yyjson_get_str(yyjson_obj_get(gen, "type"));
        out.flat = !type || std::string_view(type) == "flat";
        out.noise = type && std::string_view(type) == "noise";
        out.sea_level = static_cast<i32>(yyjson_get_sint(yyjson_obj_get(gen, "sea_level")));
        out.nether_and_end = yyjson_get_bool(yyjson_obj_get(gen, "nether_and_end"));  // (absent: a world from before them)
        if (yyjson_val* any = yyjson_obj_get(gen, "generate_structures"); yyjson_is_bool(any))
            out.generate_structures = yyjson_get_bool(any);
        if (const char* biome = yyjson_get_str(yyjson_obj_get(gen, "biome"))) {
            if (const u32 id = world::find_biome(biome); id != world::kNoId) out.biome = static_cast<u16>(id);
        }
        // The structures of the game's the world was made with. One this server does not make cannot be left
        // out: the chunks that are there have it, the ones to come would not. What packs have is theirs at every start: the list
        // says nothing of it, and where it does (one that was written before it did not) that is passed over. A pack that is
        // taken out is forgotten, as in vanilla (ChunkGeneratorStructureState.createForNormal: the sets there are).
        out.structures = {};
        const base::Bits made_here = worldgen::own_structures();
        yyjson_val* structure;
        yyjson_arr_iter structures;
        if (yyjson_arr_iter_init(yyjson_obj_get(gen, "structures"), &structures)) {
            while (ok && (structure = yyjson_arr_iter_next(&structures))) {
                const std::string_view name = yyjson_is_str(structure) ? yyjson_get_str(structure) : "";
                const u32 id = worldgen::find_structure(name);
                if (id >= worldgen::own_structure_count()) continue;
                if (!made_here.has(id)) {
                    err = path + ": the world has the structure " + std::string(name) + ", which this server does not make";
                    ok = false;
                } else {
                    out.structures.set(id);
                }
            }
        }
        if (out.flat) {
            out.layers.clear();
            yyjson_val* layer;
            yyjson_arr_iter it;
            if (yyjson_arr_iter_init(yyjson_obj_get(gen, "layers"), &it)) {
                while ((layer = yyjson_arr_iter_next(&it))) {
                    const char* block = yyjson_get_str(yyjson_obj_get(layer, "block"));
                    const u32 id = block ? world::find_block(block) : world::kNoId;
                    const i64 height = yyjson_get_sint(yyjson_obj_get(layer, "height"));
                    if (id == world::kNoId || height < 0 || height > 4064) {
                        err = path + ": a layer of the generator names no block";
                        ok = false;
                        break;
                    }
                    out.layers.push_back({world::block_info(id).default_state, static_cast<u32>(height)});
                }
            }
        }
        yyjson_val* spawn = yyjson_obj_get(root, "spawn");
        if (yyjson_arr_size(spawn) == 3) {
            for (usize i = 0; i < 3; ++i) out.spawn.pos[i] = static_cast<i32>(yyjson_get_sint(yyjson_arr_get(spawn, i)));
            out.spawn.has = true;
            // The way one faces there: absent in a world from before /setworldspawn, which faces south.
            yyjson_val* angle = yyjson_obj_get(root, "spawn_angle");
            const double yaw = yyjson_get_num(yyjson_arr_get(angle, 0)), pitch = yyjson_get_num(yyjson_arr_get(angle, 1));
            if (yyjson_arr_size(angle) == 2 && yaw >= -180.0 && yaw <= 180.0 && pitch >= -90.0 && pitch <= 90.0) {
                out.spawn.yaw = static_cast<float>(yaw);
                out.spawn.pitch = static_cast<float>(pitch);
            }
            // The dimension it is in: absent in a world from before there was more than one.
            if (yyjson_val* in = yyjson_obj_get(root, "spawn_dimension"); yyjson_is_str(in)) {
                const u32 d = dimension_named({yyjson_get_str(in), yyjson_get_len(in)});
                if (d != kNoDimension) out.spawn.dimension = static_cast<u8>(d);
            }
        }
        out.imported = yyjson_get_bool(yyjson_obj_get(root, "imported"));
        // The time: absent in a world saved before there was any, which then begins at 0. A
        // clock is taken whole or left as new (ClockState.CODEC: a rate is positive).
        yyjson_val* time = yyjson_obj_get(root, "time");
        out.kept.time.game_time = std::max<i64>(0, yyjson_get_sint(yyjson_obj_get(time, "game")));
        // ...and of the other dimensions' games, each its own count: absent - in a world from
        // before they ticked by themselves - one begins at the overworld's.
        yyjson_val* games = yyjson_obj_get(time, "games");
        for (u32 d = 0; d < kDimensions.size(); ++d) {
            if (d == kOverworldDimension) continue;
            yyjson_val* t = yyjson_obj_getn(games, kDimensions[d].name.data(), kDimensions[d].name.size());
            if (yyjson_is_int(t)) out.kept.of(d).game_time = std::max<i64>(0, yyjson_get_sint(t));
        }
        yyjson_val* clocks = yyjson_obj_get(time, "clocks");
        for (u32 i = 0; i < clock_count(); ++i) {
            yyjson_val* c = yyjson_obj_getn(clocks, clock_name(i).data(), clock_name(i).size());
            if (!yyjson_is_obj(c)) continue;
            Clock read;
            read.total_ticks = yyjson_get_sint(yyjson_obj_get(c, "total_ticks"));
            read.partial_tick = static_cast<float>(yyjson_get_num(yyjson_obj_get(c, "partial_tick")));
            yyjson_val* rate = yyjson_obj_get(c, "rate");
            read.rate = rate ? static_cast<float>(yyjson_get_num(rate)) : 1.0f;
            read.paused = yyjson_get_bool(yyjson_obj_get(c, "paused"));
            if (read.total_ticks >= 0 && read.partial_tick >= 0.0f && read.partial_tick < 1.0f && read.rate > 0.0f &&
                std::isfinite(read.rate))
                out.kept.time.clocks[i] = read;
        }
        // The weather (WeatherData.CODEC's names): absent in a world from before there was any, which is
        // then clear with a cycle that begins anew. Taken whole or not at all - a timer is no less than 0.
        if (yyjson_val* weather = yyjson_obj_get(root, "weather"); yyjson_is_obj(weather)) {
            const i64 clear = yyjson_get_sint(yyjson_obj_get(weather, "clear_weather_time"));
            const i64 rain = yyjson_get_sint(yyjson_obj_get(weather, "rain_time"));
            const i64 thunder = yyjson_get_sint(yyjson_obj_get(weather, "thunder_time"));
            constexpr i64 kMost = 0x7fffffff;
            if (clear >= 0 && clear <= kMost && rain >= 0 && rain <= kMost && thunder >= 0 && thunder <= kMost)
                out.kept.time.weather = {static_cast<i32>(clear), static_cast<i32>(rain), static_cast<i32>(thunder),
                                         yyjson_get_bool(yyjson_obj_get(weather, "raining")),
                                         yyjson_get_bool(yyjson_obj_get(weather, "thundering"))};
        }
        // WanderingTraderData, by its codec's names: any two ints, and what is missing is as in a new world.
        yyjson_val* trader = yyjson_obj_get(root, "wandering_trader");
        const auto trader_int = [&](const char* key, i32& to) {
            if (yyjson_val* v = yyjson_obj_get(trader, key); yyjson_is_int(v)) {
                const i64 n = yyjson_get_sint(v);
                if (n >= INT32_MIN && n <= INT32_MAX) to = static_cast<i32>(n);
            }
        };
        trader_int("spawn_delay", out.kept.trader.spawn_delay);
        trader_int("spawn_chance", out.kept.trader.spawn_chance);
        // The world borders, by the names of WorldBorder.Settings' codec: one that is as it is made is not there. What a number
        // may be, Border::restore knows.
        yyjson_val* borders = yyjson_obj_get(root, "world_border");
        for (u32 d = 0; d < kDimensions.size(); ++d) {
            yyjson_val* b = yyjson_obj_getn(borders, kDimensions[d].name.data(), kDimensions[d].name.size());
            if (!yyjson_is_obj(b)) continue;
            world::BorderSettings& to = out.kept.of(d).border;
            const auto number = [&](const char* key, double& v) {
                if (yyjson_val* n = yyjson_obj_get(b, key); yyjson_is_num(n)) v = yyjson_get_num(n);
            };
            const auto whole = [&](const char* key, i64 most, i64 otherwise) {
                yyjson_val* n = yyjson_obj_get(b, key);
                return yyjson_is_int(n) && yyjson_get_sint(n) >= 0 && yyjson_get_sint(n) <= most ? yyjson_get_sint(n) : otherwise;
            };
            number("center_x", to.center_x), number("center_z", to.center_z);
            number("damage_per_block", to.damage_per_block), number("safe_zone", to.safe_zone);
            to.warning_blocks = static_cast<i32>(whole("warning_blocks", INT32_MAX, to.warning_blocks));
            to.warning_time = static_cast<i32>(whole("warning_time", INT32_MAX, to.warning_time));
            number("size", to.size), number("lerp_target", to.lerp_target);
            to.lerp_time = whole("lerp_time", INT64_MAX, 0);
        }
        // Where the chunks of a data pack's dimension begin, and how high they are: [min_y, height], by its name.
        yyjson_val* heights = yyjson_obj_get(root, "heights");
        for (u32 d = 0; d < kDimensions.size(); ++d) {
            yyjson_val* const its = yyjson_obj_getn(heights, kDimensions[d].name.data(), kDimensions[d].name.size());
            yyjson_val *from = yyjson_arr_get(its, 0), *height = yyjson_arr_get(its, 1);
            if (yyjson_is_int(from) && yyjson_is_int(height))
                out.kept.of(d).min_y = static_cast<i32>(yyjson_get_sint(from)),
                out.kept.of(d).height = static_cast<i32>(yyjson_get_sint(height));
        }
        // The chunks that are forced: by the dimension's name, each as [x, z]. (One beyond where a player may be is none.)
        yyjson_val* forced = yyjson_obj_get(root, "forced_chunks");
        for (u32 d = 0; d < kDimensions.size(); ++d) {
            usize at, count;
            yyjson_val* chunk;
            yyjson_arr_foreach(yyjson_obj_getn(forced, kDimensions[d].name.data(), kDimensions[d].name.size()), at, count,
                               chunk) {
                yyjson_val *x = yyjson_arr_get(chunk, 0), *z = yyjson_arr_get(chunk, 1);
                if (yyjson_is_int(x) && yyjson_is_int(z))
                    keep_forced(out.kept.of(d).forced, yyjson_get_sint(x), yyjson_get_sint(z));
            }
        }
    }
    if (ok) {  // the game rules: one that is none, or is what it may not be, is as if nobody had set it
        usize at, count;
        yyjson_val *id, *value;
        yyjson_obj_foreach(yyjson_obj_get(root, "game_rules"), at, count, id, value) {
            const u32 rule = game_rule_named({yyjson_get_str(id), yyjson_get_len(id)});
            if (rule == kGameRuleCount) continue;
            if (kGameRules[rule].flag ? yyjson_is_bool(value)
                                      : yyjson_is_int(value) && game_rule_takes(rule, yyjson_get_sint(value)))
                out.kept.rules.set(rule,
                                   kGameRules[rule].flag ? yyjson_get_bool(value) : static_cast<i32>(yyjson_get_sint(value)));
        }
    }
    if (ok) {  // the maps: how many there are, and where they led
        if (yyjson_val* last = yyjson_obj_get(root, "last_map"); yyjson_is_int(last))
            out.kept.last_map = static_cast<i32>(std::max<i64>(-1, yyjson_get_sint(last)));
        usize at, count;
        yyjson_val* start;
        yyjson_arr_foreach(yyjson_obj_get(root, "map_starts"), at, count, start) {
            yyjson_val* name = yyjson_arr_get(start, 0);
            if (yyjson_arr_size(start) != 3 || !yyjson_is_str(name)) continue;
            out.kept.map_starts.push_back({std::string(yyjson_get_str(name), yyjson_get_len(name)),
                                           static_cast<i32>(yyjson_get_sint(yyjson_arr_get(start, 1))),
                                           static_cast<i32>(yyjson_get_sint(yyjson_arr_get(start, 2)))});
        }
    }
    if (ok) {  // the bars of /bossbar: one that cannot be read is said to be gone, and the others are there
        usize at, count;
        yyjson_val *id, *tag;
        yyjson_obj_foreach(yyjson_obj_get(root, "boss_bars"), at, count, id, tag) {
            const std::string_view name(yyjson_get_str(id), yyjson_get_len(id));
            if (!yyjson_is_str(tag) || !out.kept.bars.put_kept(name, {yyjson_get_str(tag), yyjson_get_len(tag)}))
                LOG_WARN("%s: the boss bar %.*s cannot be read: it is gone", path.c_str(), static_cast<int>(name.size()),
                         name.data());
        }
    }
    if (ok) {  // what `/schedule` has put off. (Which data packs are on was read before all this: server/packs/start.cpp.)
        const auto text = [](yyjson_val* v) { return std::string(yyjson_get_str(v), yyjson_get_len(v)); };
        usize at, count;
        yyjson_val* one;
        yyjson_arr_foreach(yyjson_obj_get(root, "scheduled_events"), at, count, one) {
            yyjson_val *id = yyjson_obj_get(one, "id"), *due = yyjson_obj_get(one, "trigger_time"),
                       *function = yyjson_obj_get(one, "function");
            if (yyjson_is_str(id) && yyjson_is_int(due) && yyjson_is_str(function))
                out.kept.scheduled.push_back(
                    {yyjson_get_sint(due), text(id), text(function), yyjson_get_bool(yyjson_obj_get(one, "tag"))});
        }
    }
    if (ok) {  // a sequence is two numbers, or it is not kept: it begins anew when it is asked for
        yyjson_val* sequences = yyjson_obj_get(root, "random_sequences");
        usize at, count;
        yyjson_val *name, *words;
        yyjson_obj_foreach(sequences, at, count, name, words) {
            yyjson_val* lo = yyjson_arr_get(words, 0);
            yyjson_val* hi = yyjson_arr_get(words, 1);
            if (yyjson_arr_size(words) != 2 || !yyjson_is_int(lo) || !yyjson_is_int(hi)) continue;
            out.kept.sequences.push_back({std::string(yyjson_get_str(name), yyjson_get_len(name)),
                                          static_cast<u64>(yyjson_get_sint(lo)), static_cast<u64>(yyjson_get_sint(hi))});
        }
        if (yyjson_val* seeds = yyjson_obj_get(root, "random_sequence_seeds"); yyjson_is_obj(seeds)) {
            const auto flag = [&](const char* key) {
                yyjson_val* v = yyjson_obj_get(seeds, key);
                return !yyjson_is_bool(v) || yyjson_get_bool(v);
            };
            out.kept.sequence_seeds = {static_cast<i32>(yyjson_get_sint(yyjson_obj_get(seeds, "salt"))),
                                       flag("include_world_seed"), flag("include_sequence_id")};
        }
        yyjson_val* ran;
        yyjson_obj_foreach(yyjson_obj_get(root, "stopwatches"), at, count, name, ran) {
            if (yyjson_is_int(ran))
                out.kept.stopwatches.push_back({std::string(yyjson_get_str(name), yyjson_get_len(name)), yyjson_get_sint(ran)});
        }
    }
    yyjson_doc_free(doc);
    return ok;
}

bool write_meta(const std::string& path, const WorldInfo& info, std::string& err) {
    const std::string tmp = temporary_name(path), json = world_json(info, info.spawn, info.kept);
    if (json.empty()) {  // (a string in it that is no text: the file that is there is better than none)
        err = "cannot write " + path + ": something in it cannot be written as text";
        return false;
    }
    // Written beside it and moved into place: a world.json is whole or not there. And it is on the disk before the world is: what
    // it says of numbers is what those in every other file mean, and no file is to have one that this has not.
    const base::File f = base::open_file(tmp.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate);
    std::string why;
    if (f < 0 || !base::pwrite_all(f, reinterpret_cast<const u8*>(json.data()), json.size(), 0) || !base::sync_file(f))
        why = base::file_error();
    if (f >= 0) base::close_file(f);
    if (why.empty() && (!base::replace_file(tmp.c_str(), path.c_str()) || !base::sync_folder(info.dir.c_str())))
        why = base::file_error();
    if (why.empty()) return true;
    err = "cannot write " + path + ": " + why;
    base::remove_file(tmp.c_str());
    return false;
}

}  // namespace

std::string world_json(const WorldInfo& info, const WorldSpawn& at, const WorldKept& kept) {
    const WorldTime& now = kept.time;
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_int(doc, root, "format",
                           !kept.made_with.empty()    ? kWorldFormatWithDimensions
                           : !kept.numbers.of.empty() ? kWorldFormatWithNumbers
                                                      : kWorldFormat);
    yyjson_mut_obj_add_int(doc, root, "data_version", proto::gen::kWorldVersion);
    yyjson_mut_obj_add_strcpy(doc, root, "version", std::string(proto::gen::kVersionName).c_str());
    yyjson_mut_obj_add_sint(doc, root, "seed", info.seed);
    yyjson_mut_val* gen = yyjson_mut_obj_add_obj(doc, root, "generator");
    yyjson_mut_obj_add_str(doc, gen, "type", info.flat ? "flat" : info.noise ? "noise" : "void");
    yyjson_mut_obj_add_strcpy(doc, gen, "biome", std::string(world::biome_name(info.biome)).c_str());
    yyjson_mut_obj_add_int(doc, gen, "sea_level", info.sea_level);
    if (info.nether_and_end) yyjson_mut_obj_add_bool(doc, gen, "nether_and_end", true);
    if (!info.generate_structures && !info.noise && !info.nether_and_end)
        yyjson_mut_obj_add_bool(doc, gen, "generate_structures", false);
    if (info.noise || info.nether_and_end) {
        yyjson_mut_val* structures = yyjson_mut_obj_add_arr(doc, gen, "structures");
        for (u32 i = 0; i < worldgen::structure_count(); ++i)
            if (info.structures.has(i))
                yyjson_mut_arr_add_strcpy(doc, structures, std::string(worldgen::structure_name(i)).c_str());
    }
    if (info.flat) {
        yyjson_mut_val* layers = yyjson_mut_obj_add_arr(doc, gen, "layers");
        for (const world::FlatGenerator::Layer& l : info.layers) {
            yyjson_mut_val* layer = yyjson_mut_arr_add_obj(doc, layers);
            yyjson_mut_obj_add_strcpy(doc, layer, "block", std::string(world::block_name(world::block_of(l.state))).c_str());
            yyjson_mut_obj_add_int(doc, layer, "height", l.height);
        }
    }
    if (at.has) {
        yyjson_mut_val* spawn = yyjson_mut_obj_add_arr(doc, root, "spawn");
        for (const i32 v : at.pos) yyjson_mut_arr_add_int(doc, spawn, v);
        yyjson_mut_val* angle = yyjson_mut_obj_add_arr(doc, root, "spawn_angle");
        yyjson_mut_arr_add_real(doc, angle, static_cast<double>(at.yaw));
        yyjson_mut_arr_add_real(doc, angle, static_cast<double>(at.pitch));
        const std::string_view in = kDimensions[at.dimension].name;
        yyjson_mut_obj_add_strncpy(doc, root, "spawn_dimension", in.data(), in.size());
    }
    yyjson_mut_obj_add_bool(doc, root, "imported", info.imported);
    yyjson_mut_val* time = yyjson_mut_obj_add_obj(doc, root, "time");
    yyjson_mut_obj_add_sint(doc, time, "game", now.game_time);
    yyjson_mut_val* games = yyjson_mut_obj_add_obj(doc, time, "games");
    for (u32 d = 0; d < kDimensions.size(); ++d) {
        // (Of one that has none of its own yet - it has never been run, or not since it had - nothing: it begins at the
        // overworld's.)
        if (d == kOverworldDimension || kept.of(d).game_time < 0) continue;
        const std::string_view name = kDimensions[d].name;
        yyjson_mut_obj_add(games, yyjson_mut_strncpy(doc, name.data(), name.size()), yyjson_mut_sint(doc, kept.game_time(d)));
    }
    yyjson_mut_val* clocks = yyjson_mut_obj_add_obj(doc, time, "clocks");
    for (u32 i = 0; i < clock_count(); ++i) {
        const Clock& c = now.clocks[i];
        yyjson_mut_val* clock = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_sint(doc, clock, "total_ticks", c.total_ticks);
        yyjson_mut_obj_add_real(doc, clock, "partial_tick", static_cast<double>(c.partial_tick));
        yyjson_mut_obj_add_real(doc, clock, "rate", static_cast<double>(c.rate));
        yyjson_mut_obj_add_bool(doc, clock, "paused", c.paused);
        yyjson_mut_obj_add(clocks, yyjson_mut_strncpy(doc, clock_name(i).data(), clock_name(i).size()), clock);
    }
    yyjson_mut_val* weather = yyjson_mut_obj_add_obj(doc, root, "weather");
    yyjson_mut_obj_add_int(doc, weather, "clear_weather_time", now.weather.clear_time);
    yyjson_mut_obj_add_int(doc, weather, "rain_time", now.weather.rain_time);
    yyjson_mut_obj_add_int(doc, weather, "thunder_time", now.weather.thunder_time);
    yyjson_mut_obj_add_bool(doc, weather, "raining", now.weather.raining);
    yyjson_mut_obj_add_bool(doc, weather, "thundering", now.weather.thundering);
    yyjson_mut_val* trader = yyjson_mut_obj_add_obj(doc, root, "wandering_trader");
    yyjson_mut_obj_add_int(doc, trader, "spawn_delay", kept.trader.spawn_delay);
    yyjson_mut_obj_add_int(doc, trader, "spawn_chance", kept.trader.spawn_chance);
    yyjson_mut_val* borders = nullptr;
    for (u32 d = 0; d < kDimensions.size(); ++d) {
        const world::BorderSettings& b = kept.of(d).border;
        if (b == world::Border().settings() || b == world::BorderSettings()) continue;
        if (!borders) borders = yyjson_mut_obj_add_obj(doc, root, "world_border");
        yyjson_mut_val* border = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_real(doc, border, "center_x", b.center_x);
        yyjson_mut_obj_add_real(doc, border, "center_z", b.center_z);
        yyjson_mut_obj_add_real(doc, border, "damage_per_block", b.damage_per_block);
        yyjson_mut_obj_add_real(doc, border, "safe_zone", b.safe_zone);
        yyjson_mut_obj_add_int(doc, border, "warning_blocks", b.warning_blocks);
        yyjson_mut_obj_add_int(doc, border, "warning_time", b.warning_time);
        yyjson_mut_obj_add_real(doc, border, "size", b.size);
        yyjson_mut_obj_add_sint(doc, border, "lerp_time", b.lerp_time);
        yyjson_mut_obj_add_real(doc, border, "lerp_target", b.lerp_target);
        const std::string_view name = kDimensions[d].name;
        yyjson_mut_obj_add(borders, yyjson_mut_strncpy(doc, name.data(), name.size()), border);
    }
    yyjson_mut_val* heights = nullptr;
    for (u32 d = 0; d < kDimensions.size(); ++d) {
        if (kept.of(d).height == 0) continue;
        if (!heights) heights = yyjson_mut_obj_add_obj(doc, root, "heights");
        yyjson_mut_val* its = yyjson_mut_arr(doc);
        yyjson_mut_arr_add_int(doc, its, kept.of(d).min_y);
        yyjson_mut_arr_add_int(doc, its, kept.of(d).height);
        const std::string_view name = kDimensions[d].name;
        yyjson_mut_obj_add(heights, yyjson_mut_strncpy(doc, name.data(), name.size()), its);
    }
    yyjson_mut_val* forced = nullptr;
    for (u32 d = 0; d < kDimensions.size(); ++d) {
        if (kept.of(d).forced.empty()) continue;
        if (!forced) forced = yyjson_mut_obj_add_obj(doc, root, "forced_chunks");
        yyjson_mut_val* chunks = yyjson_mut_arr(doc);
        for (const i64 key : kept.of(d).forced) {
            yyjson_mut_val* chunk = yyjson_mut_arr_add_arr(doc, chunks);
            yyjson_mut_arr_add_int(doc, chunk, ForcedChunks::x_of(key));
            yyjson_mut_arr_add_int(doc, chunk, ForcedChunks::z_of(key));
        }
        const std::string_view name = kDimensions[d].name;
        yyjson_mut_obj_add(forced, yyjson_mut_strncpy(doc, name.data(), name.size()), chunks);
    }
    if (std::ranges::find(kept.rules.has, true) != std::end(kept.rules.has)) {
        yyjson_mut_val* rules = yyjson_mut_obj_add_obj(doc, root, "game_rules");
        for (u32 i = 0; i < kGameRuleCount; ++i) {
            if (!kept.rules.has[i]) continue;
            const std::string name = "minecraft:" + std::string(kGameRules[i].name);
            yyjson_mut_obj_add(
                rules, yyjson_mut_strncpy(doc, name.data(), name.size()),
                kGameRules[i].flag ? yyjson_mut_bool(doc, kept.rules.value[i] != 0) : yyjson_mut_sint(doc, kept.rules.value[i]));
        }
    }
    if (!kept.sequences.empty()) {  // (a word as the long it is in vanilla's file)
        yyjson_mut_val* sequences = yyjson_mut_obj_add_obj(doc, root, "random_sequences");
        for (const RandomSequence& s : kept.sequences) {
            yyjson_mut_val* words = yyjson_mut_arr(doc);
            yyjson_mut_arr_add_sint(doc, words, static_cast<i64>(s.lo));
            yyjson_mut_arr_add_sint(doc, words, static_cast<i64>(s.hi));
            yyjson_mut_obj_add(sequences, yyjson_mut_strncpy(doc, s.name.data(), s.name.size()), words);
        }
    }
    if (const SequenceSeeds& s = kept.sequence_seeds; s != SequenceSeeds{}) {  // (as vanilla's file calls them)
        yyjson_mut_val* seeds = yyjson_mut_obj_add_obj(doc, root, "random_sequence_seeds");
        yyjson_mut_obj_add_int(doc, seeds, "salt", s.salt);
        yyjson_mut_obj_add_bool(doc, seeds, "include_world_seed", s.world_seed);
        yyjson_mut_obj_add_bool(doc, seeds, "include_sequence_id", s.sequence_id);
    }
    if (!kept.stopwatches.empty()) {  // (for how many milliseconds each has run)
        yyjson_mut_val* all = yyjson_mut_obj_add_obj(doc, root, "stopwatches");
        for (const KeptStopwatch& s : kept.stopwatches)
            yyjson_mut_obj_add(all, yyjson_mut_strncpy(doc, s.id.data(), s.id.size()), yyjson_mut_sint(doc, s.elapsed_ms));
    }
    if (kept.bars.size() != 0) {  // (each as the tag vanilla keeps of it, in SNBT)
        yyjson_mut_val* bars = yyjson_mut_obj_add_obj(doc, root, "boss_bars");
        for (const CustomBar* bar : kept.bars.in_order()) {
            const std::string tag = CustomBars::to_text(*bar);
            yyjson_mut_obj_add(bars, yyjson_mut_strncpy(doc, bar->id.data(), bar->id.size()),
                               yyjson_mut_strncpy(doc, tag.data(), tag.size()));
        }
    }
    const auto text_value = [&](const std::string& s) { return yyjson_mut_strncpy(doc, s.data(), s.size()); };
    // (packs::KeptNumbers: what the numbers in the world's files mean. Of a world that says its dimensions there is a word of it
    // in any case: a file that has lost it is known by that.)
    if (!kept.numbers.of.empty() || !kept.made_with.empty()) {
        yyjson_mut_val* registries = yyjson_mut_obj_add_obj(doc, root, "registries");
        for (const packs::KeptNumbers::Of& of : kept.numbers.of) {
            yyjson_mut_val* registry = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_uint(doc, registry, "jar", of.jar);
            yyjson_mut_val* names = yyjson_mut_obj_add_arr(doc, registry, "names");
            for (const std::string& name : of.names) yyjson_mut_arr_append(names, text_value(name));
            yyjson_mut_obj_add(registries, text_value(of.registry), registry);
        }
    }
    if (!kept.generation.empty()) yyjson_mut_obj_add_val(doc, root, "generation", text_value(kept.generation));
    if (!kept.made_with.empty()) {
        yyjson_mut_val* dimensions = yyjson_mut_obj_add_obj(doc, root, "dimensions");
        for (const auto& [name, stem] : kept.made_with)  // (each in a line: a list of climates is of megabytes)
            yyjson_mut_obj_add(dimensions, text_value(name), yyjson_mut_rawncpy(doc, stem.data(), stem.size()));
    }
    yyjson_mut_val* packs = yyjson_mut_obj_add_obj(doc, root, "data_packs");
    for (const auto& [key, ids] : {std::pair{"enabled", &kept.packs.enabled}, std::pair{"disabled", &kept.packs.disabled}}) {
        yyjson_mut_val* list = yyjson_mut_obj_add_arr(doc, packs, key);
        for (const std::string& id : *ids) yyjson_mut_arr_append(list, text_value(id));
    }
    if (!kept.packs.features.empty()) {
        yyjson_mut_val* list = yyjson_mut_obj_add_arr(doc, packs, "features");
        for (const std::string& flag : kept.packs.features) yyjson_mut_arr_append(list, text_value(flag));
    }
    if (!kept.scheduled.empty()) {
        yyjson_mut_val* events = yyjson_mut_obj_add_arr(doc, root, "scheduled_events");
        for (const ScheduledFunction& s : kept.scheduled) {
            yyjson_mut_val* event = yyjson_mut_arr_add_obj(doc, events);
            yyjson_mut_obj_add_sint(doc, event, "trigger_time", s.due);
            yyjson_mut_obj_add_val(doc, event, "id", text_value(s.name));
            yyjson_mut_obj_add_val(doc, event, "function", text_value(s.function));
            if (s.tag) yyjson_mut_obj_add_bool(doc, event, "tag", true);
        }
    }
    if (kept.last_map >= 0) yyjson_mut_obj_add_int(doc, root, "last_map", kept.last_map);
    if (!kept.map_starts.empty()) {
        yyjson_mut_val* starts = yyjson_mut_obj_add_arr(doc, root, "map_starts");
        for (const MapStart& s : kept.map_starts) {
            yyjson_mut_val* start = yyjson_mut_arr_add_arr(doc, starts);
            yyjson_mut_arr_add_strcpy(doc, start, s.structure.c_str());
            yyjson_mut_arr_add_int(doc, start, s.cx);
            yyjson_mut_arr_add_int(doc, start, s.cz);
        }
    }
    char* text = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, nullptr);
    std::string out = text ? text : "";
    std::free(text);
    yyjson_mut_doc_free(doc);
    return out;
}

base::Bits WorldInfo::structures_of(const DimensionRow& row) const {
    // (A world of no terrain has no list: of what is new to it a data pack's dimension has all there are.)
    const bool of_a_pack = row.generator != DimensionRow::kWorld && row.generator != DimensionRow::kOwn;
    if (of_a_pack && !noise && !nether_and_end)
        return generate_structures ? worldgen::with_those_of_packs(worldgen::own_structures()) : base::Bits();
    return worldgen::with_those_of_packs(structures);
}

std::unique_ptr<worldgen::NoiseGenerator> generator_of(const DimensionRow& row, i64 seed, base::Bits structures) {
    if (row.generator == DimensionRow::kFlat)
        return std::make_unique<worldgen::NoiseGenerator>(seed, std::move(structures), row.preset, row.flat);
    if (row.generator == DimensionRow::kDebug)  // (what would start there nobody places: DebugLevelSource.applyBiomeDecoration)
        return std::make_unique<worldgen::NoiseGenerator>(seed, base::Bits(), row.preset, nullptr);
    auto made = std::make_unique<worldgen::NoiseGenerator>(seed, std::move(structures), row.preset);
    made->take_the_quicker_way();
    return made;
}

i32 WorldInfo::spawn_height() const {
    if (!is_flat()) return sea_level + 1;  // (world::EmptyGenerator)
    const DimensionRow& overworld = kDimensions[kOverworldDimension];
    const proto::gen::dimension::Type& type = type_of(overworld);
    i64 all = 0;
    for (const world::FlatGenerator::Layer& layer : overworld.flat ? overworld.flat->layers : layers) all += layer.height;
    return type.min_y + static_cast<i32>(std::min<i64>(all, type.height));
}

WorldInfo::~WorldInfo() {
    for (const base::File lock : {lock_fd, players_lock_fd})
        if (lock >= 0) base::close_file(lock);
}

namespace {

// A lock file, held for as long as this process keeps it open (base::lock_file). `shared`: together with others that hold it so,
// and made by none of them - where there is none it is not held, and `lock` is none. False, with why.
bool hold(const std::string& path, bool shared, base::File& lock, std::string& why) {
    lock = base::open_file(path.c_str(), base::kOpenRead | (shared ? 0u : u32{base::kOpenWrite} | u32{base::kOpenCreate}));
    if (lock < 0) {
        if (shared && base::file_missing()) return true;
        why = path + " cannot be opened: " + base::file_error();
        return false;
    }
    if (base::lock_file(lock, shared)) return true;
    why = path + " is locked";
    return false;
}

}  // namespace

bool hold_world(const Settings& s, WorldInfo& out, std::string& err) {
    if (s.level_name.empty() || !out.dir.empty()) return true;  // (not kept; or held already)
    out.dir = s.level_name;
    out.writes = s.options.saving.world;
    std::error_code ec;
    if (out.writes) std::filesystem::create_directories(out.dir, ec);
    if (ec) {
        err = "cannot make " + out.dir + ": " + ec.message();
        return false;
    }
    // DirectoryLock: vanilla's file and vanilla's lock (FileChannel.tryLock; base::lock_file), so
    // that a world is run by one server, whichever kind. Those that only read it hold it together - as many as there are -, and
    // no other runs it meanwhile: what that wrote where they look chunks up would be nonsense to them.
    const std::string meta = out.dir + "/world.json";
    std::string why;
    if (!hold(out.dir + "/session.lock", !out.writes, out.lock_fd, why)) {
        err =
            "the world in " + out.dir + (out.lock_fd < 0 ? " cannot be held" : " is in use by another server") + " (" + why + ")";
        return false;
    }
    // (world.json is no lock in its place: who writes it puts another file there, and would hold one that is gone.)
    if (out.lock_fd < 0 && std::filesystem::exists(meta, ec))
        LOG_WARN(
            "the world in %s has no session.lock, and who only reads it makes none: nothing keeps a server out that writes it",
            out.dir.c_str());
    // Where players' files are (server/save/player_data.hpp). Without it nothing of a player is kept.
    if (s.options.saving.players) {
        out.player_dir = out.dir + "/playerstate";
        std::filesystem::create_directories(out.player_dir, ec);
        if (ec) {
            LOG_ERROR("cannot make %s: %s - nothing of a player will be kept", out.player_dir.c_str(), ec.message().c_str());
            out.player_dir.clear();
        } else if (!hold(out.player_dir + "/session.lock", false, out.players_lock_fd, why)) {
            // One owner of a file (server/save/files.hpp): of two servers that keep the same players each would write over what a
            // player did on the other since it read them. Those that only read the world may run it together - this is theirs
            // apart.
            err = "what is kept of players in " + out.player_dir +
                  (out.players_lock_fd < 0 ? " cannot be held" : " is in use by another server") + " (" + why +
                  "): this server needs a world of its own (level-name), or keeps nothing of players (saving.players=false)";
            return false;
        }
    }
    return true;
}

namespace {

// A dimension that lies otherwise than it did when this world last ran - a data pack came, or went, or says its type anew -: its
// chunks are read to the heights it has now (world/chunk_io.hpp), and what they held outside of those is gone with the next
// change of each. Vanilla does the same and says nothing; here it is said, for it is the last moment to put the pack back. `ran`:
// it is no new world, nor one that has just been imported, whose chunks are as high as they are to be.
void note_heights(WorldInfo& out, bool ran) {
    for (u32 d = 0; d < dimension_count(); ++d) {
        const proto::gen::dimension::Type& type = type_of(kDimensions[d]);
        KeptDimension& was = out.kept.of(d);
        // (Of the three nothing is written down while they have the heights they always had.)
        const bool own = d < std::size(kOwnDimensions);
        const proto::gen::dimension::Type& always = own ? proto::gen::dimension::jar::kTypes[kOwnDimensions[d].type] : type;
        const i32 min_y = was.height == 0 ? always.min_y : was.min_y, height = was.height == 0 ? always.height : was.height;
        const bool as_ever = own && type.min_y == always.min_y && type.height == always.height;
        was.min_y = as_ever ? 0 : type.min_y, was.height = as_ever ? 0 : type.height;
        if (LIKELY(!ran || (min_y == type.min_y && height == type.height))) continue;
        // (No chunk of it was ever kept. What else may lie there: its points of interest, a dragon's fight - and the folder of
        // another dimension, x:a/b in that of x:a.)
        if (!world::has_regions(out.chunk_dir(d))) continue;
        const auto from_to = [](i32 lowest, i32 blocks) {
            return "from " + std::to_string(lowest) + " to " + std::to_string(i64{lowest} + blocks);
        };
        LOG_WARN(
            "the chunks of %s in this world lie %s, and its dimension type says %s now: what is outside of that is left out, "
            "and is lost with each chunk in which something changes",
            std::string(kDimensions[d].name).c_str(), from_to(min_y, height).c_str(), from_to(type.min_y, type.height).c_str());
    }
}

bool open_it(const Settings& s, base::Workers& workers, WorldInfo& out, std::string& err) {
    out.biome = static_cast<u16>(proto::reg::worldgen_biome::kPlains);
    if (s.level_name.empty()) {
        if (!worldgen::parse_seed(s.level_seed, out.seed)) out.seed = random_seed();
        new_generator(s, out);
        LOG_INFO("level-name is empty: the world is not kept");
        return true;
    }
    if (!world::older::all_worked_out(err)) return false;
    if (!hold_world(s, out, err)) return false;
    const std::string meta = out.dir + "/world.json";
    std::error_code ec;
    // (A world that is only read cannot give numbers, and what a player has would be kept by ones that mean something else the
    // next time.)
    if (out.once.numbered && !out.writes && !out.player_dir.empty()) {
        err = "the data packs of the world in " + out.dir +
              " bring what it has given no numbers yet, and it is only read (saving.world) while what is kept of players is "
              "written: start it once with a server that may write it, or keep nothing of players (saving.players=false)";
        return false;
    }
    if (!out.writes || !s.options.saving.players)
        LOG_INFO("world %s: %s", out.dir.c_str(),
                 out.writes ? "nothing is kept of a player: whoever comes is new (saving.players)"
                 : s.options.saving.players
                     ? "it is read and never written; what is kept of players is (saving.world)"
                     : "it is read and never written, and whoever comes is new (saving.world, saving.players)");

    if (std::filesystem::exists(meta, ec)) {
        bool seeded = false;
        if (!read_meta(meta, out, seeded, err)) return false;
        // (A server of the version it is of would open the world again, and take a player's file that this one wrote for none.)
        if (out.of_older_version && !out.writes && !out.player_dir.empty()) {
            err =
                "the world in " + out.dir +
                " was saved by an older version of the game, and it is only read (saving.world) while what is kept of players is "
                "written: start it once with a server that may write it, or keep nothing of players (saving.players=false)";
            return false;
        }
        note_heights(out, true);
        LOG_INFO("world %s: %s generator%s", out.dir.c_str(), made_of(out), out.imported ? ", imported from vanilla" : "");
        if (!seeded) out.seed = random_seed();  // a world from before worlds had seeds: it has this one from now on
        // (A world of terrain from before such worlds had a spawn gets one when the game begins: Game::find_spawn.)
        // One of an older version is this one's before anything else in it is written: a server of then refuses it from now on,
        // and takes no chunk of this version's for a broken one.
        if (out.of_older_version)
            LOG_INFO("world %s: it was saved by an older version of the game%s", out.dir.c_str(),
                     out.writes
                         ? ", and is this version's from now on: no server of an older one opens it again. Each of its files is "
                           "read as what it is, and is this version's when it is next written"
                         : "");
        if ((seeded && !out.once.numbered && !out.once.generation_is_new && !out.of_older_version) || !out.writes) return true;
        return write_meta(meta, out, err);
    }
    // A world that is made here has the seed the settings name; one that vanilla made has its own.
    if (!worldgen::parse_seed(s.level_seed, out.seed)) out.seed = random_seed();
    if (std::filesystem::exists(out.dir + "/level.dat", ec)) {
        if (!out.writes) {
            err = "the world in " + out.dir +
                  " is a vanilla world: it has to be taken over once, by a server that may write it (saving.world)";
            return false;
        }
        if (!import_world(out.dir, workers, out, err)) return false;
        note_heights(out, false);
    } else {
        new_generator(s, out);
        note_heights(out, false);
        LOG_INFO("world %s: a new %s world", out.dir.c_str(), made_of(out));
        if (!out.writes) return true;
    }
    return write_meta(meta, out, err);
}

}  // namespace

bool open_world(const Settings& s, base::Workers& workers, WorldInfo& out, std::string& err) {
    if (!open_it(s, workers, out, err)) return false;
    // MinecraftServer.findRespawnDimension: "respawnLevel != null ? respawnLevel : this.overworld()". In vanilla that is the
    // overworld at the numbers of the other dimension's place; here it is where the overworld would have a world begin.
    if (out.spawn.has && !dimensions_of(s.options, out.without).has(out.spawn.dimension)) {
        const std::string_view in = kDimensions[out.spawn.dimension].name;
        LOG_WARN(
            "the world's spawn is in %.*s, which this server does not have: whoever is new, or has no place of its own to come "
            "back to, appears where the overworld begins",
            static_cast<int>(in.size()), in.data());
        out.spawn_elsewhere = std::exchange(out.spawn, {});
    }
    return true;
}

}  // namespace server
