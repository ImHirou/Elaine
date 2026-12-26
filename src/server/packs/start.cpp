// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/start.hpp"

#include <yyjson.h>

#include <filesystem>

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

bool file_of(const std::string& dir, const char* name, std::string& bytes) {
    PackFiles world;
    world.open_folder(dir);
    PackFile file;
    std::string why;
    Allowance may{PackFiles::kMostFile};
    return world.find(name, file) && world.read(file, may, bytes, why);
}

// world.json's `data_packs`. One from before there were any has none: DataPackConfig.DEFAULT, to which every pack is new. (That
// the file is what it should be is open_world's to say.)
Config of_world_json(std::string_view bytes) {
    Config out;
    Json json;
    std::string why;
    if (!json.parse(bytes, why)) return out;
    yyjson_val* const said = member(json.root(), "data_packs");
    const auto names = [&](const char* key, std::vector<std::string>& to) {
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(member(said, key), i, n, one) {
            if (yyjson_is_str(one)) to.emplace_back(text_of(one));
        }
    };
    if (!said) return out;
    out = {{}, {}};
    names("enabled", out.enabled);
    names("disabled", out.disabled);
    return out;
}

// LevelStorageSource.readDataConfig: "DataPacks" of level.dat, whose two lists have to be there.
Config of_level_dat(std::string_view file) {
    std::vector<u8> bytes;
    nbt::Doc doc;
    if (!world::inflate_gzip({reinterpret_cast<const u8*>(file.data()), file.size()}, bytes) ||
        doc.parse(bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone)
        return {};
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
    Config out;
    return names("Enabled", out.enabled) && names("Disabled", out.disabled) ? out : Config{};
}

}  // namespace

void find_packs(const Settings& s, WorldInfo& world) {
    Opened& o = world.packs;
    Config kept = of_settings(s);
    if (!s.level_name.empty()) {
        o.place.folder = s.level_name + "/datapacks";
        o.place.writes = s.options.saving.world;
        o.place.links = (fs::path(s.level_name).parent_path() / "allowed_symlinks.txt").string();
        std::string bytes;
        if (file_of(s.level_name, "world.json", bytes))
            kept = of_world_json(bytes);
        else if (file_of(s.level_name, "level.dat", bytes))
            kept = of_level_dat(bytes);
    }
    o.level = static_cast<u8>(s.function_permission_level);
    if (s.safe_mode) LOG_WARN("Safe mode active, only vanilla datapack will be loaded");
    auto all = std::make_shared<Repository>();
    all->available = discover(o.place);
    configure(*all, kept, s.safe_mode);
    world.kept.packs = s.safe_mode ? Config{} : all->config();
    o.resources = std::make_shared<const Resources>(all->those(all->selected));
    o.repository = std::move(all);
}

bool read_once(WorldInfo& world, std::string&) {
    warn_of_unread(*world.packs.resources, When::kOnce);
    return true;
}

void read_first(WorldInfo& world, void (*commands)(cmd::Registry&)) {
    Opened& o = world.packs;
    o.commands = commands;
    u32 broken = 0;
    o.library = read_library(*o.resources, {o.level, commands}, 1, broken);
    if (broken) LOG_WARN("%u of what the data packs hold cannot be read, and is left out (above)", broken);
    o.resources.reset();
}

}  // namespace server::packs
