// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/start.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "proto/live.hpp"
#include "proto/wire.hpp"
#include "server/blocks/trial_config.hpp"
#include "server/packs/fingerprint.hpp"
#include "server/packs/followed.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/read/dimensions.hpp"
#include "server/packs/read/template_rows.hpp"
#include "server/packs/reader.hpp"
#include "server/packs/resources.hpp"
#include "server/packs/tags.hpp"
#include "server/packs/told.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "server/tests/registry.hpp"
#include "world/region.hpp"
#include "worldgen/biomes.hpp"

namespace server::packs {

namespace fs = std::filesystem;

namespace {

// DedicatedServerProperties.getDatapackConfig: of a world that is made new.
Config of_settings(const Settings& s) {
    const auto split = [](std::string_view ids) {  // "Splitter.on(',').trimResults()"
        std::vector<std::string> to;
        while (!ids.empty()) {
            const usize comma = ids.find(',');
            std::string_view id = ids.substr(0, comma);
            ids = comma == std::string_view::npos ? std::string_view() : ids.substr(comma + 1);
            while (id.starts_with(' ')) id.remove_prefix(1);
            while (id.ends_with(' ')) id.remove_suffix(1);
            if (!id.empty()) to.emplace_back(id);
        }
        return to;
    };
    return {split(s.initial_enabled_packs), split(s.initial_disabled_packs)};
}

// One of the world's own files, whole. kBroken, with `why`: it is there, and cannot be had. Whoever went on as if there was none
// would switch on every pack that somebody has switched off - and write that.
enum class Found : u8 { kNone, kRead, kBroken };
constexpr u64 kMostOfWorld = 256u << 20;  // (what `/schedule` has put off is the most of world.json: TimerQueue::kMostBytes)

Found file_of(const std::string& path, std::string& bytes, std::string& why) {
    const base::File f = base::open_file(path.c_str(), base::kOpenRead);
    if (f < 0) {
        if (base::file_missing()) return Found::kNone;
        why = path + " cannot be read: " + base::file_error();
        return Found::kBroken;
    }
    const i64 size = base::file_size(f);
    bool ok = size >= 0 && static_cast<u64>(size) <= kMostOfWorld;
    if (ok) {
        bytes.resize(static_cast<usize>(size));
        ok = size == 0 || base::pread_all(f, reinterpret_cast<u8*>(bytes.data()), bytes.size(), 0);
        if (!ok) why = path + " cannot be read: " + base::file_error();
    } else {
        why = size < 0 ? path + " cannot be read: " + base::file_error()
                       : path + " is of " + std::to_string(size) + " bytes: this server wrote none that is so large";
    }
    base::close_file(f);
    return ok ? Found::kRead : Found::kBroken;
}

// world.json's `registries` (KeptNumbers): "minecraft:enchantment": {"jar": 43, "names": ["x:haste"]}. It is what the numbers
// in the world's files mean: with a mistake in it none of them can be read.
bool numbers_of(yyjson_val* said, KeptNumbers& out) {
    if (!said) return true;
    if (!yyjson_is_obj(said)) return false;
    usize i, n;
    yyjson_val *key, *of;
    yyjson_obj_foreach(said, i, n, key, of) {
        KeptNumbers::Of& to = out.of.emplace_back();
        to.registry = text_of(key);
        yyjson_val *const jar = member(of, "jar"), *const names = member(of, "names");
        if (!yyjson_is_uint(jar) || yyjson_get_uint(jar) > 0xffff || !yyjson_is_arr(names)) return false;
        to.jar = static_cast<u32>(yyjson_get_uint(jar));
        usize k, m;
        yyjson_val* one;
        std::set<std::string_view> seen;
        yyjson_arr_foreach(names, k, m, one) {
            if (!yyjson_is_str(one) || !seen.insert(text_of(one)).second) return false;
            to.names.emplace_back(text_of(one));
        }
    }
    std::ranges::sort(out.of, {}, &KeptNumbers::Of::registry);
    return std::ranges::adjacent_find(out.of, {}, &KeptNumbers::Of::registry) == out.of.end();
}

std::string text_written(yyjson_val* value) {
    usize length = 0;
    char* const text = yyjson_val_write(value, 0, &length);
    std::string out = text ? std::string(text, length) : "null";
    std::free(text);
    return out;
}

// world.json's `dimensions` (WorldKept::made_with): "x:moon": {"type": ..., "generator": {...}}. False: it is not what this
// server writes.
bool made_with_of(yyjson_val* said, WorldKept& out) {
    if (!said) return true;
    if (!yyjson_is_obj(said) || yyjson_obj_size(said) > kMostDimensions) return false;
    usize i, n;
    yyjson_val *key, *stem;
    yyjson_obj_foreach(said, i, n, key, stem) {
        proto::Identifier id;
        if (!proto::parse_identifier(text_of(key), id) || (!yyjson_is_obj(stem) && !yyjson_is_null(stem))) return false;
        out.made_with.emplace_back(std::string(id.ns) + ":" + std::string(id.path), text_written(stem));
    }
    return true;
}

// How a start is helped that comes to nothing, behind what is wrong.
constexpr std::string_view kWaysOut =
    "Mend it, or take the pack out of the world's datapacks/. (--safeMode starts with no pack but the server's own - and what "
    "packs have brought into the world is forgotten by all that is read then, for good: copy the world first)";

// world.json's `data_packs`, and the numbers it has given. One from before there were any has none: DataPackConfig.DEFAULT, to
// which every pack is new.
bool of_world_json(const std::string& path, std::string_view bytes, Config& out, WorldKept& world, std::string& why) {
    KeptNumbers& numbers = world.numbers;
    Json json;
    std::string wrong;
    if (!json.parse(bytes, wrong, false, kMostOfWorld)) {
        why = path + " cannot be read: " + wrong;
        return false;
    }
    if (!numbers_of(section_of(json.root(), "registries"), numbers)) {
        why = path +
              ": what it says of the registries is not what this server writes (\"registries\": {\"minecraft:enchantment\": " +
              "{\"jar\": 43, \"names\": [\"x:y\"]}}). It is what the numbers of data packs' entries in the world's files mean: "
              "put back what was there";
        return false;
    }
    if (yyjson_get_sint(member(json.root(), "format")) == kWorldFormatWithNumbers && numbers.of.empty()) {
        why = path + " is of the format of a world whose data packs' entries have numbers (" +
              std::to_string(kWorldFormatWithNumbers) + "), and does not say which (\"registries\"): put back what was there";
        return false;
    }
    world.generation = text_of(member(json.root(), "generation"));
    yyjson_val* const dimensions = section_of(json.root(), "dimensions");
    if (!made_with_of(dimensions, world) ||
        (!dimensions && yyjson_get_sint(member(json.root(), "format")) == kWorldFormatWithDimensions)) {
        why = path + ": what it says of the dimensions the world was made with is not what this server writes (\"dimensions\": " +
              "{\"minecraft:overworld\": {\"type\": ..., \"generator\": {...}}}): put back what was there";
        return false;
    }
    yyjson_val* const said = section_of(json.root(), "data_packs");
    if (!said) return true;
    out = {{}, {}, {}};
    const auto names = [&](const char* key, std::vector<std::string>& to, bool needed = true) {
        yyjson_val* const list = member(said, key);
        usize i, n;
        yyjson_val* one;
        bool ok = yyjson_is_arr(list) || (!list && !needed);
        yyjson_arr_foreach(list, i, n, one) {
            ok = ok && yyjson_is_str(one);
            to.emplace_back(text_of(one));
        }
        return ok;
    };
    if (names("enabled", out.enabled) && names("disabled", out.disabled) && names("features", out.features, false)) return true;
    why = path +
          ": what it says of the data packs is not what this server writes (\"data_packs\": {\"enabled\": [\"vanilla\"], " +
          "\"disabled\": []}). Without it every pack in datapacks/ would be switched on; take it out if that is what you want";
    return false;
}

// LevelStorageSource.readDataConfig: "DataPacks" of level.dat, whose two lists have to be there - of one that says something
// else of them the default is taken, and that is logged (".resultOrPartial(LOGGER::error).orElse(DEFAULT)"). False: it is no
// level.dat at all.
bool of_level_dat(const std::string& path, std::string_view file, Config& out, std::string& why) {
    std::vector<u8> bytes;
    nbt::Doc doc;
    if (!world::inflate_gzip({reinterpret_cast<const u8*>(file.data()), file.size()}, bytes) ||
        doc.parse(bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone) {
        why = path + " cannot be read: it is no level.dat";
        return false;
    }
    const auto inner = [](nbt::Tag tag, std::string_view name) {
        return tag.type == nbt::kCompound ? tag.get(name) : nbt::Tag{};
    };
    const nbt::Tag data = inner(doc.root(), "Data"), said = inner(data, "DataPacks");
    const auto names = [&](std::string_view key, std::vector<std::string>& to, nbt::Tag of) {
        const nbt::Tag list = inner(of, key);
        if (list.type != nbt::kList) return false;
        to.clear();
        for (const nbt::Tag one : list.elements()) {
            if (one.type != nbt::kString) return false;
            std::string id = nbt::to_utf8(one.str());
            if (proto::utf16_units(id) >= 0) to.push_back(std::move(id));  // (another could be written into no world.json)
        }
        return true;
    };
    Config of_it;
    if (names("Enabled", of_it.enabled, said) && names("Disabled", of_it.disabled, said))
        out = std::move(of_it);
    else if (said.type != nbt::kEnd)
        LOG_ERROR("%s: what it says of the data packs (DataPacks) cannot be read: every pack there is is new to it",
                  path.c_str());
    // (FeatureFlags.CODEC; an identifier need not have its namespace.)
    names("enabled_features", out.features, data);
    for (std::string& flag : out.features)
        if (flag.find(':') == std::string::npos) flag.insert(0, "minecraft:");
    return true;
}

// What there is in a pack that a world does not go on without, by the names of its files alone, and whichever of its overlays
// are on: what a world is made of (Kind::refuses), for what is generated without it is there for good - or what the world has
// given a number, for that is not gone, and would be forgotten. "": nothing. Where not all of the pack can be seen, that is said.
std::string of_the_world(const Pack& pack, const KeptNumbers& numbers) {
    PackFiles files;
    Allowance may;
    std::vector<PackFile> listed;
    std::string why;
    if (!pack.archive) files.open_folder(pack.path);
    if (!pack.archive || files.open_archive(pack.path, may, why)) files.list("", may, listed, why);
    for (const PackFile& f : listed) {
        std::string_view path = f.path;
        const auto within = [&](std::string_view* part) {  // (its first part taken off)
            const usize slash = path.find('/');
            if (slash == std::string_view::npos) return false;
            if (part) *part = path.substr(0, slash);
            path.remove_prefix(slash + 1);
            return true;
        };
        std::string_view space;
        if ((!path.starts_with("data/") && !within(nullptr)) || !path.starts_with("data/") || !within(nullptr) || !within(&space))
            continue;
        std::string folder;
        if (!kind_of(path, &folder)) continue;
        const Kind* const kind = kind_named(folder);
        if (!kind) continue;  // (tags)
        if (kind->refuses) return "it has " + f.path + ": what a world is made of is there for good";
        const std::string id = std::string(space) + ":" +
                               std::string(path.substr(folder.size() + 1, path.size() - folder.size() - 1 - kind->ending.size()));
        const auto its = std::ranges::find(numbers.of, "minecraft:" + folder, &KeptNumbers::Of::registry);
        if (its != numbers.of.end() && std::ranges::find(its->names, id) != its->names.end())
            return "it has " + id + " of minecraft:" + folder + ", which the world would forget";
    }
    return why.empty() ? std::string() : "what it has of the world cannot be told (" + why + ")";
}

// Whether the server goes on without these packs, each of which is there and is left out whole, as the log says: not where one
// has something of the world's (of_the_world). False, with `err`.
bool goes_without(const std::vector<Pack>& packs, const KeptNumbers& numbers, std::string& err) {
    for (const Pack& p : packs) {
        const std::string its = p.path.empty() ? std::string() : of_the_world(p, numbers);
        if (its.empty()) continue;
        err = "Failed to load the data packs: " + p.id + " cannot be read, and " + its + ", so the server does not start. " +
              std::string(kWaysOut);
        return false;
    }
    return true;
}

// `packs` come to be the same packs but for the one that is more than is read of any. `time`: how many of them there were with
// it - from the third on none is left but the program's own, for a start is not held up for longer than that. False, with `err`:
// goes_without, or what is too much is what the world was made with, which is no pack's and is never left out.
bool without_refused(const Resources& all, u32 time, const KeptNumbers& numbers, std::vector<Pack>& packs, std::string& err) {
    const std::string refused = all.refused().id;
    if (UNLIKELY(!all.refused().texts.empty())) {
        err =
            "Failed to load the data packs: " + refused + " is not read, for " + all.may().why() +
            ". A world does not go on without that, so the server does not start: take a data pack out of the world's datapacks/";
        return false;
    }
    LOG_ERROR("The data pack %s is not read, for %s", refused.c_str(), all.may().why().c_str());
    if (time > 2) LOG_ERROR("No data pack is read: three of them are more than is read of any");
    std::vector<Pack> left, out;
    for (const Pack& p : all.packs()) (p.id == refused || (time > 2 && !p.path.empty()) ? out : left).push_back(p);
    packs = std::move(left);
    return goes_without(out, numbers, err);
}

// The packs laid over one another, those left out that are refused. `out` null: there is none left but the program's own. False,
// with `err`: goes_without.
bool lay(std::vector<Pack> packs, u32& refused, const KeptNumbers& numbers, std::shared_ptr<Resources>& out, std::string& err) {
    for (out = nullptr; !only_own(packs);) {
        auto all = std::make_shared<Resources>(std::move(packs), &lies_there_at_the_start);
        if (LIKELY(!all->may().over())) {
            if (!goes_without(all->in_part(), numbers, err)) return false;
            out = std::move(all);
            return true;
        }
        if (!without_refused(*all, ++refused, numbers, packs, err)) return false;
    }
    return true;
}

// The world's own word of its dimensions, laid beneath the packs (WorldDimensions.bake: a pack's `dimension/` is ahead of it).
std::vector<Pack> over_the_worlds_own(const WorldKept& world, std::vector<Pack> packs, bool spare = false) {
    Pack own;
    own.spare = spare;
    own.id = "the world itself (world.json: dimensions)";
    for (const auto& [name, stem] : world.made_with) {
        const usize colon = name.find(':');
        if (stem != "null")
            own.texts.emplace_back("data/" + name.substr(0, colon) + "/dimension/" + name.substr(colon + 1) + ".json", stem);
    }
    std::ranges::sort(own.texts);
    if (!own.texts.empty()) packs.insert(packs.begin(), std::move(own));
    return packs;
}

// What a new world is made with (DedicatedServerProperties.WorldDimensionData.create): the dimensions of the preset that
// `level-type` names, a pack's or the jar's - those that this server says otherwise than in its own words: the jar's `normal` and
// `flat` are WorldInfo's, and so are a nether and an end as `normal` has them. `packs`: null: none is on. False, with `err`.
// `settled`: what `generator-settings` says is among them.
bool make_with_level_type(const Settings& s, const Resources* packs, WorldKept& world, bool& settled, std::string& err) {
    constexpr std::string_view kFolder = "worldgen/world_preset", kNormal = "minecraft:normal", kFlat = "minecraft:flat",
                               kOverworld = "minecraft:overworld";
    std::string type;  // Identifier.tryParse
    if (proto::Identifier id; proto::parse_identifier(s.level_type, id)) type = std::string(id.ns) + ":" + std::string(id.path);
    settled = type == kFlat && !s.generator_settings.empty();
    if ((!packs || !packs->touched(kFolder)) && !settled && (type == kNormal || type == kFlat)) return true;

    std::optional<Resources> jars;  // (no pack is on: of the jar's own files these alone are looked at)
    if (!packs) {
        std::vector<Pack> own(1);
        own[0].id = kVanilla, own[0].source = Pack::kBuiltIn;
        packs = &jars.emplace(std::move(own), [](std::string_view folder) { return folder == "worldgen/world_preset"; });
    }
    const auto stack_of = [&](std::string_view name) {
        const usize colon = name.find(':');
        return packs->stack(name.substr(0, colon), std::string(kFolder) + "/" + std::string(name.substr(colon + 1)) + ".json");
    };
    std::span<const Resources::Resource> its = type.empty() ? std::span<const Resources::Resource>() : stack_of(type);
    if (its.empty()) {
        // "worldPresets.get(WorldPresets.NORMAL).or(() -> worldPresets.listElements().findAny())"
        std::string found(kNormal);
        its = stack_of(kNormal);
        packs->each(kFolder, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
            if (its.empty()) its = stack, found = id;
        });
        LOG_WARN("Failed to parse level-type %s, defaulting to %s", s.level_type.c_str(), found.c_str());
        type = found;
        if (its.empty()) {
            err = "Invalid datapack contents: can't find default preset";
            return false;
        }
    }
    if (packs->own(its.back()) && !settled && (type == kNormal || type == kFlat)) return true;

    const auto wrong = [&](const std::string& what) {
        err = "level-type " + s.level_type + ": the preset " + type + " (" + packs->pack_of(its.back()).id + "): " + what +
              ". The server does not start: a world is made of that. " + std::string(kWaysOut);
        return false;
    };
    std::string bytes, why;
    Json json, normal;
    if (!packs->read(its.back(), bytes, why) || !json.parse(bytes, why)) return wrong(why);
    yyjson_val* const dimensions = member(json.root(), "dimensions");
    if (!yyjson_is_obj(dimensions)) return wrong("No key dimensions");
    for (const Resources::Resource& r : stack_of(kNormal))
        if (packs->own(r)) normal.parse(packs->own_text(r), why);
    const auto as_ever = [&](std::string_view name, yyjson_val* stem) {
        yyjson_val* const was = member(member(normal.root(), "dimensions"), std::string(name).c_str());
        return was && yyjson_equals(was, stem);
    };
    std::set<std::string> named;
    usize i, n;
    yyjson_val *key, *stem;
    yyjson_obj_foreach(dimensions, i, n, key, stem) {
        proto::Identifier id;
        if (!proto::parse_identifier(text_of(key), id))
            return wrong("Not a valid resource location: " + std::string(text_of(key)));
        std::string name = std::string(id.ns) + ":" + std::string(id.path);
        named.insert(name);
        const bool below = name == kOwnDimensions[kNetherDimension].name || name == kOwnDimensions[kEndDimension].name;
        if ((below && !s.generate_nether_and_end) || ((below || name == kOverworld) && as_ever(name, stem))) continue;
        std::string text = text_written(stem);
        if (name == kOverworld && settled) {
            // "worldDimensions.replaceOverworldGenerator(registries, new FlatLevelSource(parsedSettings.get()))"
            Json given;
            if (!given.parse(s.generator_settings, why, true) || !yyjson_is_obj(given.root())) {  // (set_key: so none comes here)
                err = "generator-settings is no JSON object" + (why.empty() ? std::string() : " (" + why + ")");
                return false;
            }
            text = "{\"type\":" + text_written(member(stem, "type")) +
                   ",\"generator\":{\"type\":\"minecraft:flat\",\"settings\":" + text_written(given.root()) + "}}";
        }
        world.made_with.emplace_back(std::move(name), std::move(text));
    }
    if (!named.contains(std::string(kOverworld))) return wrong("Missing overworld dimension");
    for (const u32 d :
         {kNetherDimension, kEndDimension})  // (WorldDimensions.dimensions: a level is made of each it has, and of no other)
        if (const std::string name(kOwnDimensions[d].name); !named.contains(name)) world.made_with.emplace_back(name, "null");
    return true;
}

// The packs that the world has on and that lie there, and are not on: discover and configure have said why. (One that lies there
// no more is gone, as in vanilla.)
std::vector<Pack> there_and_not_on(const Config& kept, const Repository& all, const std::string& folder) {
    std::vector<Pack> out;
    for (const std::string& id : kept.enabled) {
        constexpr std::string_view kOfTheWorld = "file/";
        if (all.on(id) || !id.starts_with(kOfTheWorld) || folder.empty()) continue;
        const std::string name = id.substr(kOfTheWorld.size());  // (a level.dat may be anybody's: what is no name leads nowhere)
        if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos) continue;
        const fs::path at = fs::path(folder) / name;
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(at, ec))) continue;
        Pack& pack = out.emplace_back();
        pack.id = id, pack.path = at.string(), pack.archive = fs::is_regular_file(at, ec);
    }
    return out;
}

// What is wrong of what is read once. Of a kind that a world is made of nothing may be: the server does not start, for what is
// generated is there for good. All else is left out, a file or - where it is of no one file, or the jar's own - all that the
// packs have of the kind; and what is left is read again. (Another may have named what is left out: that is wrong then, and goes
// the next time. It comes to an end, for each time there is less; where there cannot be, the server does not start either.)
//
// What is left out is not gone: its name is there and has its number (numbers.hpp), and what has it keeps it.
bool leave_out(Resources& all, const Problems& problems, std::string& err) {
    const auto its = [&](const Problems::Wrong& w) {  // (its place in the pack, or the kind)
        return w.path.empty() ? "minecraft:" + w.folder : "data/" + w.space + "/" + w.path;
    };
    const auto refuse = [&](const Problems::Wrong& w, std::string_view why) {
        const std::span<const Resources::Resource> stack = all.stack(w.space, w.path);
        err = "Failed to load the data packs: " + its(w) + (stack.empty() ? "" : " of " + all.pack_of(stack.back()).id) + ": " +
              w.what + ". " + std::string(why) + "the server does not start. " + std::string(kWaysOut);
        return false;
    };
    std::set<std::string> gone;  // (of one file there may be more to say than one thing)
    bool less = false;
    for (const Problems::Wrong& w : problems.all())
        if (const Kind* const kind = kind_named(w.folder); kind && kind->refuses && !gone.contains(its(w))) {
            const std::span<const Resources::Resource> stack = all.stack(w.space, w.path);
            if (stack.empty() || !all.pack_of(stack.back()).spare)
                return refuse(w, "A world is made of that, and what is made is there for good, so ");
            // ("FlatLevelGeneratorSettings.CODEC.parse(...).resultOrPartial(LOGGER::error)", and then without them.)
            LOG_ERROR("generator-settings: %s: the world is made without it", w.what.c_str());
            gone.insert(its(w));
            less = all.leave_out(w.space, w.path);
        }
    if (less) return true;
    for (const Problems::Wrong& w : problems.all()) {
        if (!gone.insert(its(w)).second) continue;
        const bool file = !w.path.empty() && all.leave_out(w.space, w.path);
        if (!file && !all.leave_out(w.folder)) continue;
        less = true;
        const bool another = file && !all.stack(w.space, w.path).empty();
        LOG_WARN("%s is left out%s. %s", its(w).c_str(), file ? "" : ": all that the data packs have of the kind",
                 another ? "What lies beneath it counts" : "What the world has of it stays, and does nothing until it is mended");
    }
    return less || refuse(problems.all()[0], "No data pack says that, and without it ");
}

}  // namespace

bool find_packs(const Settings& s, WorldInfo& world, std::string& err) {
    Opened& o = world.packs;
    Config kept = of_settings(s);
    bool anew = true;  // there is no world yet
    if (!s.level_name.empty()) {
        o.place.folder = s.level_name + "/datapacks";
        o.place.writes = s.options.saving.world;
        o.place.links = (fs::path(s.level_name).parent_path() / "allowed_symlinks.txt").string();
        const std::string ours = s.level_name + "/world.json", theirs = s.level_name + "/level.dat";
        std::string bytes;
        const Found of_ours = file_of(ours, bytes, err);
        if (of_ours == Found::kBroken) return false;
        if (of_ours == Found::kRead) {
            o.was_there = true, anew = false;
            kept = Config{};
            if (!of_world_json(ours, bytes, kept, world.kept, err)) return false;
        } else {
            const Found of_theirs = file_of(theirs, bytes, err);
            if (of_theirs == Found::kBroken) return false;
            if (of_theirs == Found::kRead) {
                kept = Config{}, anew = false;
                if (!of_level_dat(theirs, bytes, kept, err)) return false;
            }
        }
    }
    o.level = static_cast<u8>(s.function_permission_level);
    if (s.safe_mode) LOG_WARN("Safe mode active, only vanilla datapack will be loaded");
    if (s.safe_mode && !world.kept.numbers.of.empty())
        LOG_WARN(
            "What data packs have brought into this world - enchantments, variants, biomes - is forgotten by every player, "
            "mob and chunk that is read now, for good: if that is not what you want, stop the server and copy the world first");
    auto all = std::make_shared<Repository>();
    all->available = discover(o.place);
    configure(*all, kept, s.safe_mode, anew);
    world.kept.packs = s.safe_mode ? Config{all->selected, {}, all->features} : all->config();
    if (!s.safe_mode && !goes_without(there_and_not_on(kept, *all, o.place.folder), world.kept.numbers, err)) return false;
    u32 refused = 0;
    if (!lay(over_the_worlds_own(world.kept, all->those(all->selected)), refused, world.kept.numbers, o.resources, err))
        return false;
    if (anew) {
        bool settled = false;
        if (!make_with_level_type(s, o.resources.get(), world.kept, settled, err)) return false;
        if (!world.kept.made_with.empty() &&
            !lay(over_the_worlds_own(world.kept, o.resources ? o.resources->packs() : all->those(all->selected), settled),
                 refused, world.kept.numbers, o.resources, err))
            return false;
    }
    o.repository = std::move(all);
    return true;
}

namespace {

// The table of dimensions (server/dimensions.hpp): those there are, as they were read, and behind them the names of all that data
// packs have brought into this world and that are there no more. False, with `err`.
bool lay_dimensions_of(const KeptNumbers& kept, Once& made, std::string& err) {
    const auto its = std::ranges::find(kept.of, proto::reg::dimension::kKey, &KeptNumbers::Of::registry);
    const std::span<const std::string> names =
        its != kept.of.end() ? std::span<const std::string>(its->names) : std::span<const std::string>();
    if (LIKELY(!made.dimensions && names.empty())) return true;
    const std::span<const DimensionRow> rows = dimensions_of(made);
    if (lay_dimensions({rows.begin(), rows.end()}, names, made.rows, err)) return true;
    err = "Failed to load the data packs: " + err + ". The server does not start. " + std::string(kWaysOut);
    return false;
}

// What is read once (RegistryDataLoader), behind the numbers of all: they are there before the first reader runs. `kept`: the
// world's, and what they come to be. `files`: null: no pack is on - what the world had of packs is known to be gone. False, with
// `err`: the server does not start. (Where files->may() is over it is not all there is.)
bool read_once(Resources* files, KeptNumbers& kept, Once& made, std::string& err) {
    const KeptNumbers before = kept;
    for (;;) {
        made.tables.undo();
        made.numbers = {}, made.rows = {}, made.tests.reset(), made.start = {}, made.trials.reset(), made.environment.reset(),
        made.sounds.reset(), made.spawns.reset(), made.features.reset(), made.world.reset(), made.templates.reset(),
        made.made_of.clear(), made.told = {}, made.tags.reset(), made.generation.clear(), made.dimensions.reset();
        set_of_the_start({}), set_trial_configs(nullptr);
        kept = before;
        if (!make_numbers(files, kept, &takes_entries, made.numbers, err)) return false;
        made.tables.apply(made.numbers.patches());
        if (!files) {  // (the world may have templates of its own all the same, and dimensions that packs of before have brought)
            TemplateRows(nullptr, made.world_dir).put(made);
            if (!made.made_of.empty()) made.generation = fingerprint(nullptr, made.made_of);
            if (!lay_dimensions_of(kept, made, err)) return false;
            made.tables.apply(made.rows.patches());
            return true;
        }
        const Numbers numbers;
        const Compilation no_lines;
        made.tags = read_tags(files, numbers, nullptr);
        Problems problems(*files);
        Told told;
        read_kinds(Reading{*files, numbers, problems, no_lines, nullptr, made.tags.get(), false, &told}, made);
        if (problems.none() || files->may().over()) {
            if (!told.all(made.told, err)) return false;
            made.start.files = kept_to_follow({*files, numbers, problems, no_lines, nullptr, made.tags.get()});
            const Reading all{*files, numbers, problems, no_lines, nullptr, made.tags.get()};
            made.generation = fingerprint(&all, made.made_of);
            break;
        }
        if (!leave_out(*files, problems, err)) return false;
    }
    if (!files->may().over() && !lay_dimensions_of(kept, made, err)) return false;  // (over: it is read again)
    made.tables.apply(made.rows.patches());
    // (No pack's fault: who made the kind readable has forgotten one of the tables that go by its numbers.)
    for (const proto::gen::ByEntry& t : proto::gen::tables_by_entry()) {
        if (LIKELY(*t.rows >= t.needs())) continue;
        err = "The table " + std::string(t.table) + " has " + std::to_string(*t.rows) + " rows, and needs " +
              std::to_string(t.needs()) + " with what the data packs add to " +
              std::string(proto::reg::registries[t.registry].key) +
              ": that is a mistake in this server. Start it with --safeMode, or without that pack";
        return false;
    }
    // ChunkGenerator.validate: the features of each generator's biomes have an order. (No one file's fault, and a world is made
    // of it. Where a pack took more than there is, half of it is here, which is no pack's word: it is read again without that.)
    std::vector<u8> leaves_out(proto::gen::worldgen::kPresets.size());
    for (const DimensionRow& d : dimensions_of(made))
        if (d.generator == DimensionRow::kDebug || d.generator == DimensionRow::kFlat)
            leaves_out[d.preset] = worldgen::kNoCarvers | (d.flat && d.flat->features ? 0 : worldgen::kNoFeatures);
    if (std::string why; !files->may().over() && !worldgen::biomes_are_whole(why, leaves_out)) {
        err = "Failed to load the data packs: " + why +
              ". A world is made of that, and what is made is there for good, so the server does not start. " +
              std::string(kWaysOut);
        return false;
    }
    if (made.tests) set_tests(std::move(*made.tests));
    made.start.tags = made.tags, made.start.sounds = made.sounds;
    made.start.item_sets = proto::gen::loot::kItemSets, made.start.set_items = proto::gen::loot::kSetItems;
    set_of_the_start(made.start), set_trial_configs(made.trials);
    return true;
}

}  // namespace

bool read_packs(WorldInfo& world, void (*commands)(cmd::Registry&), std::string& err) {
    Opened& o = world.packs;
    o.commands = commands;
    if (o.resources) warn_of_unread(*o.resources, When::kOnce);
    if (!o.place.folder.empty()) world.once.world_dir = fs::path(o.place.folder).parent_path().string();
    for (u32 refused = 0;;) {
        KeptNumbers kept = world.kept.numbers;
        if (!read_once(o.resources.get(), kept, world.once, err)) return false;
        u32 broken = 0;
        o.library = read_library(o.resources.get(), {o.level, commands}, 1, broken, nullptr, world.once.tags);
        if (UNLIKELY(!o.library)) {  // (all that was made of that pack goes with it: its numbers, its rows)
            std::vector<Pack> left;
            if (!without_refused(*o.resources, ++refused, world.kept.numbers, left, err) ||
                !lay(std::move(left), refused, world.kept.numbers, o.resources, err))
                return false;
            continue;
        }
        if (broken) LOG_WARN("%u of what the data packs hold cannot be read, and is left out (above)", broken);
        world.once.numbered = kept != world.kept.numbers;
        world.kept.numbers = std::move(kept);
        world.once.generation_is_new = world.once.generation != world.kept.generation;
        if (o.was_there && world.once.generation_is_new)
            LOG_WARN(
                "The data packs do not say of world generation what they said when this world last ran: chunks that are made "
                "from now "
                "on may not meet those that are there");
        world.kept.generation = world.once.generation;
        if (kDimensions[kOverworldDimension].generator == DimensionRow::kWorld)  // (`generator-settings` that came to nothing)
            std::erase_if(world.kept.made_with,
                          [](const auto& one) { return one.first == kDimensions[kOverworldDimension].name; });
        for (const auto& [name, stem] : world.kept.made_with)  // (what a pack brings all the same is there)
            for (const u32 d : {kNetherDimension, kEndDimension})
                if (stem == "null" && kDimensions[d].name == name && kDimensions[d].generator == DimensionRow::kOwn)
                    world.without |= 1u << d;
        o.resources.reset();
        world.in_force->put(o.library->tables), world.in_force->started();
        base::LiveTables::seal();
        return true;
    }
}

}  // namespace server::packs
