// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/start.hpp"

#include <yyjson.h>

#include <algorithm>
#include <filesystem>
#include <set>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "proto/wire.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/reader.hpp"
#include "server/packs/resources.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "server/tests/registry.hpp"
#include "world/region.hpp"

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

// world.json's `data_packs`, and the numbers it has given. One from before there were any has none: DataPackConfig.DEFAULT, to
// which every pack is new.
bool of_world_json(const std::string& path, std::string_view bytes, Config& out, KeptNumbers& numbers, std::string& why) {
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
    yyjson_val* const said = section_of(json.root(), "data_packs");
    if (!said) return true;
    out = {{}, {}};
    const auto names = [&](const char* key, std::vector<std::string>& to) {
        yyjson_val* const list = member(said, key);
        usize i, n;
        yyjson_val* one;
        bool ok = yyjson_is_arr(list);
        yyjson_arr_foreach(list, i, n, one) {
            ok = ok && yyjson_is_str(one);
            to.emplace_back(text_of(one));
        }
        return ok;
    };
    if (names("enabled", out.enabled) && names("disabled", out.disabled)) return true;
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
    const nbt::Tag said = inner(inner(doc.root(), "Data"), "DataPacks");
    const auto names = [&](std::string_view key, std::vector<std::string>& to) {
        const nbt::Tag list = inner(said, key);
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
    if (names("Enabled", of_it.enabled) && names("Disabled", of_it.disabled))
        out = std::move(of_it);
    else if (said.type != nbt::kEnd)
        LOG_ERROR("%s: what it says of the data packs (DataPacks) cannot be read: every pack there is is new to it",
                  path.c_str());
    return true;
}

// The same packs but for the one that is more than is read of any. `time`: how many of them there were with it - from the third
// on none is left but the program's own, for a start is not held up for longer than that.
std::vector<Pack> without_refused(const Resources& all, u32 time) {
    std::vector<Pack> packs = all.packs();
    const std::string refused = all.refused().id;
    LOG_ERROR("The data pack %s is not read, for %s", refused.c_str(), all.may().why().c_str());
    if (time > 2) LOG_ERROR("No data pack is read: three of them are more than is read of any");
    std::erase_if(packs, [&](const Pack& p) { return p.id == refused || (time > 2 && !p.path.empty()); });
    return packs;
}

// The packs laid over one another, those left out that are refused. Null: there is none left but the program's own.
std::shared_ptr<Resources> laid(std::vector<Pack> packs, u32& refused) {
    while (!only_own(packs)) {
        auto all = std::make_shared<Resources>(std::move(packs), &lies_there_at_the_start);
        if (LIKELY(!all->may().over())) return all;
        packs = without_refused(*all, ++refused);
    }
    return nullptr;
}

// What is wrong of what is read once. Of a kind that a world is made of nothing may be: the server does not start, for what is
// generated is there for good. All else is left out, a file or - where it is of no one file, or the jar's own - all that the
// packs have of the kind; and what is left is read again. (Another may have named what is left out: that is wrong then, and goes
// the next time. It comes to an end, for each time there is less; where there cannot be, the server does not start either.)
bool leave_out(Resources& all, const Problems& problems, std::string& err) {
    const auto its = [&](const Problems::Wrong& w) {  // (its place in the pack, or the kind)
        return w.path.empty() ? "minecraft:" + w.folder : "data/" + w.space + "/" + w.path;
    };
    const auto refuse = [&](const Problems::Wrong& w, std::string_view why) {
        const std::span<const Resources::Resource> stack = all.stack(w.space, w.path);
        err = "Failed to load the data packs: " + its(w) + (stack.empty() ? "" : " of " + all.pack_of(stack.back()).id) + ": " +
              w.what + ". " + std::string(why) + "the server does not start. Mend it, take the pack out of the world's " +
              "datapacks/, or start once with --safeMode, which leaves all packs but the server's own aside";
        return false;
    };
    for (const Problems::Wrong& w : problems.all())
        if (const Kind* const kind = kind_named(w.folder); kind && kind->refuses)
            return refuse(w, "A world is made of that, and what is made is there for good, so ");
    std::set<std::string> gone;  // (of one file there may be more to say than one thing)
    bool less = false;
    for (const Problems::Wrong& w : problems.all()) {
        if (!gone.insert(its(w)).second) continue;
        const bool file = !w.path.empty() && all.leave_out(w.space, w.path);
        if (!file && !all.leave_out(w.folder)) continue;
        less = true;
        LOG_WARN("%s is left out%s", its(w).c_str(), file ? "" : ": all that the data packs have of the kind");
    }
    return less || refuse(problems.all()[0], "No data pack says that, and without it ");
}

}  // namespace

bool find_packs(const Settings& s, WorldInfo& world, std::string& err) {
    Opened& o = world.packs;
    Config kept = of_settings(s);
    if (!s.level_name.empty()) {
        o.place.folder = s.level_name + "/datapacks";
        o.place.writes = s.options.saving.world;
        o.place.links = (fs::path(s.level_name).parent_path() / "allowed_symlinks.txt").string();
        const std::string ours = s.level_name + "/world.json", theirs = s.level_name + "/level.dat";
        std::string bytes;
        const Found of_ours = file_of(ours, bytes, err);
        if (of_ours == Found::kBroken) return false;
        if (of_ours == Found::kRead) {
            kept = Config{};
            if (!of_world_json(ours, bytes, kept, world.kept.numbers, err)) return false;
        } else {
            const Found of_theirs = file_of(theirs, bytes, err);
            if (of_theirs == Found::kBroken) return false;
            if (of_theirs == Found::kRead) {
                kept = Config{};
                if (!of_level_dat(theirs, bytes, kept, err)) return false;
            }
        }
    }
    o.level = static_cast<u8>(s.function_permission_level);
    if (s.safe_mode) LOG_WARN("Safe mode active, only vanilla datapack will be loaded");
    auto all = std::make_shared<Repository>();
    all->available = discover(o.place);
    configure(*all, kept, s.safe_mode);
    world.kept.packs = s.safe_mode ? Config{} : all->config();
    u32 refused = 0;
    o.resources = laid(all->those(all->selected), refused);
    o.repository = std::move(all);
    return true;
}

namespace {

// What is read once (RegistryDataLoader), behind the numbers of all: they are there before the first reader runs. `kept`: the
// world's, and what they come to be. `files`: null: no pack is on - what the world had of packs is known to be gone. False, with
// `err`: the server does not start. (Where files->may() is over it is not all there is.)
bool read_once(Resources* files, KeptNumbers& kept, Once& made, std::string& err) {
    const KeptNumbers before = kept;
    for (;;) {
        made.tables.undo();
        made.numbers = {}, made.rows = {}, made.tests.reset();
        kept = before;
        if (!make_numbers(files, kept, &takes_entries, made.numbers, err)) return false;
        made.tables.apply(made.numbers.patches());
        if (!files) return true;
        const Numbers numbers;
        const Compilation no_lines;
        Problems problems(*files);
        read_kinds(Reading{*files, numbers, problems, no_lines}, made);
        if (problems.none() || files->may().over()) break;
        if (!leave_out(*files, problems, err)) return false;
    }
    made.tables.apply(made.rows.patches());
    if (made.tests) set_tests(std::move(*made.tests));
    return true;
}

}  // namespace

bool read_packs(WorldInfo& world, void (*commands)(cmd::Registry&), std::string& err) {
    Opened& o = world.packs;
    o.commands = commands;
    if (o.resources) warn_of_unread(*o.resources, When::kOnce);
    for (u32 refused = 0;;) {
        KeptNumbers kept = world.kept.numbers;
        if (!read_once(o.resources.get(), kept, world.once, err)) return false;
        u32 broken = 0;
        o.library = read_library(o.resources.get(), {o.level, commands}, 1, broken);
        if (UNLIKELY(!o.library)) {  // (all that was made of that pack goes with it: its numbers, its rows)
            o.resources = laid(without_refused(*o.resources, ++refused), refused);
            continue;
        }
        if (broken) LOG_WARN("%u of what the data packs hold cannot be read, and is left out (above)", broken);
        world.once.numbered = kept != world.kept.numbers;
        world.kept.numbers = std::move(kept);
        o.resources.reset();
        return true;
    }
}

}  // namespace server::packs
