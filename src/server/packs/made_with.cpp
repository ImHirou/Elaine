// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/made_with.hpp"

#include <yyjson.h>

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

#include "base/log.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "server/dimensions.hpp"
#include "server/packs/json.hpp"
#include "server/packs/resources.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kOverworld = kOwnDimensions[kOverworldDimension].name;
bool nether_or_end(std::string_view name) {
    return name == kOwnDimensions[kNetherDimension].name || name == kOwnDimensions[kEndDimension].name;
}

// An identifier in full; "": it is none.
std::string full_name(std::string_view said) {
    proto::Identifier id;
    return proto::parse_identifier(said, id) ? std::string(id.ns) + ":" + std::string(id.path) : std::string();
}

auto its_place(WorldKept& kept, std::string_view name) {
    return std::ranges::find(kept.made_with, name, &std::pair<std::string, std::string>::first);
}

// WorldDimensions.dimensions: a level is made of each there is, and of no other.
void no_other_levels(WorldKept& kept, const std::set<std::string>& there) {
    for (const u32 d : {kNetherDimension, kEndDimension})
        if (const std::string name(kOwnDimensions[d].name); !there.contains(name)) kept.made_with.emplace_back(name, kNoLevel);
}

}  // namespace

bool made_with_of(yyjson_val* said, bool third, WorldKept& out) {
    if (!yyjson_is_obj(said) || yyjson_obj_size(said) > kMostDimensions) return false;
    usize i, n;
    yyjson_val *key, *stem;
    yyjson_obj_foreach(said, i, n, key, stem) {
        std::string name = full_name(text_of(key)), text = minified(stem);
        const bool right =
            is_stem(text) || (name == kOverworld ? text == kTheWorldsGenerator : nether_or_end(name) && text == kNoLevel);
        if (name.empty() || !right || its_place(out, name) != out.made_with.end()) return false;
        out.made_with.emplace_back(std::move(name), std::move(text));
    }
    if (its_place(out, kOverworld) != out.made_with.end()) return true;
    if (third) out.made_with.emplace_back(kOverworld, kTheWorldsGenerator);
    return third;
}

bool make_with_level_type(const Settings& s, const Resources* packs, WorldInfo& world, std::string& settings, std::string& err) {
    constexpr std::string_view kFolder = "worldgen/world_preset", kNormal = "minecraft:normal", kFlat = "minecraft:flat";
    std::string type = s.preset();
    const auto as_the_jar_has_it = [&] {
        world.begins_flat = type == kFlat;
        return true;
    };
    const bool said = !s.generator_settings.empty();
    if ((!packs || !packs->touched(kFolder)) && (type == kNormal || (type == kFlat && !said))) return as_the_jar_has_it();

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
        type = kNormal, its = stack_of(kNormal);
        packs->each(kFolder, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
            if (its.empty()) its = stack, type = id;
        });
        LOG_WARN("Failed to parse level-type %s, defaulting to %s", s.level_type.c_str(), type.c_str());
        if (its.empty()) {
            err = "Invalid datapack contents: can't find default preset";
            return false;
        }
    }
    // ("if (worldPreset.is(WorldPresets.FLAT))": of the one that is taken in the end, whoever says what that is.)
    const bool jars_own = packs->own(its.back()), settled = said && type == kFlat;
    if (jars_own && !settled && (type == kNormal || type == kFlat)) return as_the_jar_has_it();

    const auto wrong = [&](const std::string& what) {
        err = "level-type " + s.level_type + ": the preset " + type + " (" + packs->pack_of(its.back()).id + "): " + what +
              ". A world is made of that, and what is made is there for good, so the server does not start. Mend it, or name "
              "another level-type";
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
        yyjson_val* const was = member(member(normal.root(), "dimensions"), name);
        return was && yyjson_equals(was, stem);
    };
    std::set<std::string> there;
    usize i, n;
    yyjson_val *key, *stem;
    yyjson_obj_foreach(dimensions, i, n, key, stem) {
        const std::string name = full_name(text_of(key));
        if (name.empty()) return wrong("Not a valid resource location: " + std::string(text_of(key)));
        if (!there.insert(name).second) return wrong("Duplicate entry for key: '" + name + "'");
        if (name == kOverworld) {
            // (Said here, for a pack's `dimension/` may be ahead of it, and nobody look at it until that goes. Such a world
            // begins as no other does - frozen at every start, at noon, with rules of its own and everybody looking on:
            // MinecraftServer.setupDebugLevel -, and that is not here.)
            if (const std::string_view by = text_of(member(member(stem, "generator"), "type"));
                full_name(by) == "minecraft:debug")
                return wrong("This server has no world whose overworld is minecraft:debug");
            world.begins_flat = jars_own && type == kFlat;
            const bool own_words = *world.begins_flat || as_ever(name, stem);
            world.kept.made_with.emplace_back(name, own_words ? std::string(kTheWorldsGenerator) : minified(stem));
            if (!settled) continue;
            // "worldDimensions.replaceOverworldGenerator(registries, new FlatLevelSource(parsedSettings.get()))"
            Json given;
            if (!given.parse(s.generator_settings, why, true) || !yyjson_is_obj(given.root())) {  // (set_key: so none comes here)
                err = "generator-settings is no JSON object" + (why.empty() ? std::string() : " (" + why + ")");
                return false;
            }
            settings = "{\"type\":" + minified(member(stem, "type")) +
                       ",\"generator\":{\"type\":\"minecraft:flat\",\"settings\":" + minified(given.root()) + "}}";
        } else if (!nether_or_end(name) || (s.generate_nether_and_end && !as_ever(name, stem))) {
            world.kept.made_with.emplace_back(name, minified(stem));
        }
    }
    if (!there.contains(std::string(kOverworld))) return wrong("Missing overworld dimension");
    no_other_levels(world.kept, there);
    return true;
}

bool take_over(nbt::Tag data, WorldKept& out, std::string& why) {
    const auto inner = [](nbt::Tag tag, std::string_view name) {
        return tag.type == nbt::kCompound ? tag.get(name) : nbt::Tag{};
    };
    const auto id_of = [&](nbt::Tag tag) { return tag.type == nbt::kString ? full_name(tag.str()) : std::string(); };
    // What cannot be read of it is not left out: what is made from then on would be another world's. (Vanilla does not open such
    // a one either: WorldGenSettings.CODEC, and "getOrThrow".)
    if (!inner(data, "seed").numeric()) {
        why = "it does not say the seed of its world (\"seed\")";
        return false;
    }
    const nbt::Tag dimensions = inner(data, "dimensions");
    if (inner(dimensions, kOverworld).type != nbt::kCompound) return true;  // (vanilla does not run it either)
    std::set<std::string> there;
    for (const nbt::Tag stem : dimensions.entries()) {
        const std::string said = nbt::to_utf8(stem.name()), name = full_name(said);
        if (name.empty() || stem.type != nbt::kCompound) {
            why = "its dimension \"" + said.substr(0, 100) + (name.empty() ? "\" has a name that is none" : "\" is none");
            return false;
        }
        if (!there.insert(name).second) continue;
        const auto own = std::ranges::find(kOwnDimensions, std::string_view(name), &DimensionRow::name);
        const std::string made_by = id_of(inner(inner(stem, "generator"), "type")), type = id_of(inner(stem, "type"));
        const bool overworld = name == kOverworld;
        if (own != std::end(kOwnDimensions) && (made_by == "minecraft:noise" || (overworld && made_by != "minecraft:flat"))) {
            if (overworld) out.made_with.emplace_back(name, kTheWorldsGenerator);
            if (const std::string_view as = proto::reg::dimension_type::kNames[own->type]; !type.empty() && type != as)
                LOG_WARN(
                    "%s of this world is of the dimension type %s, which is not taken over: what lies in it is read as %s has it",
                    name.c_str(), type.c_str(), std::string(as).c_str());
            continue;
        }
        std::string text = json_of(stem);
        if (!is_stem(text)) {  // (a string with half a pair in it)
            why = "its dimension \"" + name + "\" has something in it that is no text";
            return false;
        }
        out.made_with.emplace_back(name, std::move(text));
    }
    no_other_levels(out, there);
    return true;
}

std::vector<Pack> over_the_worlds_own(const WorldKept& kept, std::vector<Pack> packs, std::string_view name,
                                      const std::string& settings) {
    if (!settings.empty()) {
        Pack& said = *packs.emplace(packs.begin());
        said.id = "generator-settings", said.spare = true;
        said.texts.emplace_back("data/minecraft/dimension/overworld.json", settings);
    }
    Pack own;
    own.id = name;
    for (const auto& [dimension, stem] : kept.made_with) {
        const usize colon = dimension.find(':');
        if (is_stem(stem))
            own.texts.emplace_back("data/" + dimension.substr(0, colon) + "/dimension/" + dimension.substr(colon + 1) + ".json",
                                   stem);
    }
    std::ranges::sort(own.texts);
    if (!own.texts.empty()) packs.insert(packs.begin(), std::move(own));
    return packs;
}

void settle(WorldInfo& world) {
    auto& all = world.kept.made_with;
    for (auto& [name, stem] : world.once.made_with) {
        if (name == kOverworld) world.begins_flat = false;  // (it is of the stem)
        if (const auto at = its_place(world.kept, name); at != all.end())
            at->second = std::move(stem);
        else
            all.emplace_back(name, std::move(stem));
    }
    world.once.made_with.clear();
    if (std::ranges::all_of(all, [](const auto& one) { return one.second == kTheWorldsGenerator; })) all.clear();
}

}  // namespace server::packs
