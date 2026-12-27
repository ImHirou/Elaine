// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/pools.hpp"

#include <algorithm>
#include <utility>

#include "server/packs/kinds.hpp"
#include "worldgen/template.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

namespace {

// (A list of elements within a list, a pool written out in a pool, a group of aliases within a group.)
constexpr u32 kDeepest = 16;
// StructureTemplatePool: "Codec.intRange(1, 150).fieldOf("weight")".
constexpr i32 kMostWeight = 150;
constexpr std::string_view kProjections[] = {"rigid", "terrain_matching"};
constexpr std::string_view kLiquids[] = {"apply_waterlogging", "ignore_waterlogging"};
// Heightmap.Types
constexpr std::string_view kHeightmaps[] = {"WORLD_SURFACE_WG", "WORLD_SURFACE",   "OCEAN_FLOOR_WG",
                                            "OCEAN_FLOOR",      "MOTION_BLOCKING", "MOTION_BLOCKING_NO_LEAVES"};
constexpr u32 kMostHeight = 4064;  // DimensionType.Y_SIZE

std::string_view plain(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : std::string_view(); }

inline auto says(const jg::Alias& r) { return std::tie(r.kind, r.alias, r.first, r.count, r.total); }
inline auto says(const jg::AliasEntry& r) { return std::tie(r.a, r.n, r.weight); }
inline auto says(const jg::Structure& r) {  // (its aliases beside)
    return std::tie(r.start_pool, r.start_jigsaw, r.max_depth, r.start_low, r.start_high, r.expansion_hack, r.heightmap,
                    r.max_horizontal, r.max_vertical, r.pad_bottom, r.pad_top, r.waterlog, r.alias_count, r.height);
}

// (Whether two rows say the same: append_rows.)
constexpr auto kSame = [](const auto& a, const auto& b) {
    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(a)>, u16>)
        return a == b;
    else
        return says(a) == says(b);
};

template <class T>
std::vector<T> of_the_program(const base::Rows<T>& rows) {
    return {rows.begin(), rows.end()};
}

}  // namespace

Pools::Pools(const Reading& r, WorldRows& rows, Once& out)
    : r_(r),
      rows_(rows),
      out_(out),
      pools_(of_the_program(jg::kPools)),
      elements_(of_the_program(jg::kElements)),
      children_(of_the_program(jg::kChildren)),
      pool_elements_(of_the_program(jg::kPoolElements)),
      structures_(of_the_program(jg::kStructures)),
      aliases_(of_the_program(jg::kAliases)),
      alias_groups_(of_the_program(jg::kAliasGroups)),
      alias_entries_(of_the_program(jg::kAliasEntries)),
      template_rows_(of_the_program(tpl::kTemplates)),
      lacks_(elements_.size()) {
    for (u32 i = 0; i < pools_.size(); ++i) named_.emplace(pools_[i].name, static_cast<u16>(i));
    for (u32 i = 0; i < tpl::kNames.size(); ++i) words_.emplace(tpl::kNames[i], static_cast<u16>(i));
    for (u32 i = 0; i < template_rows_.size(); ++i) templates_.emplace(template_rows_[i].name, static_cast<u16>(i));
}

void Pools::done() {
    // The pool a word of the templates is the name of: of packs' as well.
    std::vector<u16> of_name(tpl::kNames.size(), kNoPool);
    for (u32 i = 0; i < of_name.size(); ++i)
        if (const auto at = named_.find(tpl::kNames[i]); at != named_.end()) of_name[i] = at->second;
    out_.rows.take(jg::kPoolOfName, std::move(of_name));
    out_.rows.take(jg::kPools, std::move(pools_));
    out_.rows.take(jg::kElements, std::move(elements_));
    out_.rows.take(jg::kChildren, std::move(children_));
    out_.rows.take(jg::kPoolElements, std::move(pool_elements_));
    out_.rows.take(jg::kStructures, std::move(structures_));
    out_.rows.take(jg::kAliases, std::move(aliases_));
    out_.rows.take(jg::kAliasGroups, std::move(alias_groups_));
    out_.rows.take(jg::kAliasEntries, std::move(alias_entries_));
    out_.rows.take(tpl::kTemplates, std::move(template_rows_));
}

u16 Pools::word(std::string_view id) const {
    const auto at = words_.find(id);
    return at != words_.end() ? at->second : kNoWord;
}
u16 Pools::row_named(std::string_view id) const {
    const auto at = named_.find(id);
    return at != named_.end() ? at->second : kNoPool;
}

// ---------------------------------------------------------------------------- the registry

void Pools::read() {
    const Numbers::Of& numbers = r_.numbers.of("worldgen/template_pool");
    // Every one has its row before any is read: they name one another.
    for (u32 n = 0; n < numbers.count(); ++n) {
        const std::string_view id = numbers.name(n);
        if (id.empty() || named_.contains(id)) continue;
        if (pools_.size() >= kNoPool || !r_.files.may().keep(sizeof(jg::Pool) + id.size() * 2))
            return;  // (which refuses the pack)
        const std::span<const char> name = out_.rows.hold(std::vector<char>(id.begin(), id.end()));
        named_.emplace(std::string_view(name.data(), name.size()), static_cast<u16>(pools_.size()));
        pools_.push_back({{name.data(), name.size()}, kNoPool, 0, 0, 0});
    }
    r_.each("worldgen/template_pool", [&](const Element& e, std::string& why) {
        Record in(r_, e, why);
        const u16 row = row_named(e.id);
        if (row == kNoPool) return in.no("there are more pools than there may be of all packs");
        pool(in, row);
        return in.good();
    });
}

// StructureTemplatePool.DIRECT_CODEC, into a row that is there.
void Pools::pool(Record& in, u16 row) {
    const u16 fallback = pool_of(in, "fallback");
    std::vector<u16> drawn;  // (each as often as it weighs)
    i32 tallest = 0;
    in.each("elements", [&](Record& its) {
        const i32 weight = its.whole("weight", 1, kMostWeight);
        its.within("element", [&](Record& what) {
            std::string lacks;
            const u16 made = element(what, nullptr, lacks, 0);
            if (!what.good()) return;
            if (!r_.files.may().keep(static_cast<u64>(weight) * sizeof(u16)))
                return void(what.no("there is more of it than is kept"));
            drawn.insert(drawn.end(), static_cast<usize>(weight), made);
            // getMaxSize: the tallest of its elements but those that are empty.
            const auto high = [&](const auto& self, u16 of) -> i32 {
                const jg::Element& e = elements_[of];
                switch (e.type) {
                    case jg::ElementType::kEmpty: return 0;
                    case jg::ElementType::kFeature: return 1;
                    case jg::ElementType::kList: {
                        i32 most = 0;
                        for (u32 i = e.a; i < u32{e.a} + e.children; ++i) most = std::max(most, self(self, children_[i]));
                        return most;
                    }
                    default: {  // (one of no size has a box from -1 to 0)
                        const i32 size = template_rows_[e.a].size_y;
                        return (size > 0 ? size - 1 : 1) + 1;
                    }
                }
            };
            tallest = std::max(tallest, high(high, made));
        });
    });
    if (!in.good()) return;
    // (What there is of it already is not kept once more.)
    jg::Pool& its = pools_[row];
    const bool as_it_was =
        its.count == drawn.size() &&
        std::equal(drawn.begin(), drawn.end(), pool_elements_.begin() + static_cast<std::ptrdiff_t>(its.first),
                   [&](u16 a, u16 b) { return a == b || (lacks_[a] == lacks_[b] && same(elements_[a], elements_[b])); });
    if (!as_it_was) {
        its.first = static_cast<u32>(pool_elements_.size()), its.count = static_cast<u32>(drawn.size());
        pool_elements_.insert(pool_elements_.end(), drawn.begin(), drawn.end());
    }
    its.fallback = fallback, its.max_size = tallest;
}

u16 Pools::pool_of(Record& in, std::string_view key) {
    u16 row = kNoPool;
    const u32 number = in.holder(key, "worldgen/template_pool", [&](Record& its) {
        // One that is written out where it stands: it has no name, and no jigsaw finds it.
        if (++written_out_ > kDeepest || pools_.size() >= kNoPool || !r_.files.may().keep(sizeof(jg::Pool))) {
            its.no("It is nested deeper than this server reads");
        } else {
            row = static_cast<u16>(pools_.size());
            pools_.push_back({{}, kNoPool, 0, 0, 0});
            pool(its, row);
        }
        --written_out_;
    });
    if (number != Numbers::kNone) row = row_named(r_.numbers.of("worldgen/template_pool").name(number));
    return row;
}

// ---------------------------------------------------------------------------- elements

u16 Pools::template_of(Record& in, const std::string& id, std::string& lacks) {
    const usize colon = id.find(':');
    const std::string path = "structure/" + id.substr(colon + 1) + ".nbt";
    const std::span<const Resources::Resource> stack = r_.files.stack(id.substr(0, colon), path);
    const auto known = templates_.find(id);
    // (StructureTemplateManager.getOrCreate: of a name there is none of an empty one is handed out.)
    if (!stack.empty() && !r_.files.own(stack.back())) lacks = "the template " + id + " of a data pack";
    if (known != templates_.end()) return known->second;
    if (template_rows_.size() >= 0xFFFF || !r_.files.may().keep(sizeof(tpl::Template) + id.size() * 2))
        return in.no("there are more templates than there may be of all packs"), 0;
    const std::span<const char> name = out_.rows.hold(std::vector<char>(id.begin(), id.end()));
    const std::string_view its(name.data(), name.size());
    templates_.emplace(its, static_cast<u16>(template_rows_.size()));
    template_rows_.push_back({its, 0, 0, 0, 0, 0, 0, 0, 0});
    return static_cast<u16>(template_rows_.size() - 1);
}

// PlacedFeature.CODEC: the program has those that its own features and biomes come to, by their names.
u16 Pools::feature_of(Record& in, std::string& lacks) {
    const Record::Both at = in.look("feature");
    std::string id;
    if (!at.json) return in.no("No key feature"), 0;
    if (!Record::is_id(at.json, id)) {
        if (!Record::is_record(at.json)) return in.no("No placed feature"), 0;
        lacks = "a placed feature that is written out in a pool";
        return 0;
    }
    const usize colon = id.find(':');
    const std::span<const Resources::Resource> stack =
        r_.files.stack(id.substr(0, colon), "worldgen/placed_feature/" + id.substr(colon + 1) + ".json");
    const auto row = std::ranges::find(ft::kPlacedNames, std::string_view(id));
    // (As the server starts, the jar's files are laid only of the kinds that somebody reads, and this is none yet: the jar has
    // the one it has a row for.)
    if (stack.empty() && row != ft::kPlacedNames.end() && !kind_named("worldgen/placed_feature")->read())
        return static_cast<u16>(row - ft::kPlacedNames.begin());
    if (stack.empty()) return in.no("Failed to get element ResourceKey[minecraft:worldgen/placed_feature / " + id + "]"), 0;
    if (!r_.files.own(stack.back()) || row == ft::kPlacedNames.end()) return lacks = "the placed feature " + id, u16{0};
    return static_cast<u16>(row - ft::kPlacedNames.begin());
}

bool Pools::same(const jg::Element& a, const jg::Element& b) const {
    if (a.type != b.type || a.rigid != b.rigid || a.liquid != b.liquid || a.children != b.children) return false;
    if (a.type != jg::ElementType::kList)
        return a.a == b.a && rows_.same({a.processors, a.processor_count}, {b.processors, b.processor_count});
    for (u32 i = 0; i < a.children; ++i)
        if (children_[a.a + i] != children_[b.a + i] && !same(elements_[children_[a.a + i]], elements_[children_[b.a + i]]))
            return false;
    return true;
}

// StructurePoolElement.CODEC. `rigid`: how the list it is in is projected, which holds for what is in it
// (ListPoolElement.setProjectionOnEachElement).
u16 Pools::element(Record& in, const bool* rigid, std::string& lacks, u32 deep) {
    if (deep > kDeepest) return in.no("It is nested deeper than this server reads"), 0;
    const std::string type = in.id("element_type");
    const std::string_view kind = plain(type);
    jg::Element row{};
    row.rigid = true;
    const auto projected = [&] {
        const bool own = in.one_of("projection", kProjections) == 0;
        row.rigid = rigid ? *rigid : own;
    };
    if (kind == "empty_pool_element") {
        row.type = jg::ElementType::kEmpty;
    } else if (kind == "single_pool_element" || kind == "legacy_single_pool_element") {
        row.type = kind == "single_pool_element" ? jg::ElementType::kSingle : jg::ElementType::kLegacySingle;
        const std::string location = in.id("location");
        rows_.lacks.clear();
        const ft::ProcessorList list = rows_.processors(in, "processors");
        projected();
        row.liquid =
            static_cast<u8>(in.has("override_liquid_settings") ? 1 + in.one_of("override_liquid_settings", kLiquids) : 0);
        if (!in.good()) return 0;
        lacks = std::exchange(rows_.lacks, {});
        row.processors = list.first, row.processor_count = list.count;
        row.a = template_of(in, location, lacks);
    } else if (kind == "feature_pool_element") {
        row.type = jg::ElementType::kFeature;
        row.a = feature_of(in, lacks);
        projected();
    } else if (kind == "list_pool_element") {
        row.type = jg::ElementType::kList;
        projected();
        const bool as = row.rigid;
        std::vector<u16> all;
        bool any = false;
        in.each("elements", [&](Record& its) {
            std::string its_lacks;
            all.push_back(element(its, &as, its_lacks, deep + 1));
            if (its.good()) any |= elements_[all.back()].type != jg::ElementType::kEmpty;
            if (!its_lacks.empty()) lacks = its_lacks;
        });
        if (!in.good()) return 0;
        if (all.empty()) return in.no("Elements are empty"), 0;
        // (Its box is the one around those that have one: of none vanilla stops where it asks.)
        if (!any) return in.no("Unable to calculate boundingbox for ListPoolElement"), 0;
        row.a = append_rows(in, r_.files.may(), children_, std::span<const u16>(all), kSame);
        row.children = static_cast<u16>(all.size());
    } else {
        return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/structure_pool_element]: " + type),
               0;
    }
    if (!in.good()) return 0;

    for (usize i = 0; i < elements_.size(); ++i)
        if (same(elements_[i], row) && lacks_[i] == lacks) return static_cast<u16>(i);
    if (elements_.size() >= 0xFFFF || !r_.files.may().step(elements_.size()) ||
        !r_.files.may().keep(sizeof row + sizeof(std::string)))
        return in.no("there are more elements of pools than there may be of all packs"), 0;
    elements_.push_back(row);
    lacks_.push_back(lacks);
    return static_cast<u16>(elements_.size() - 1);
}

// ---------------------------------------------------------------------------- what a structure says of pools

// PoolAliasBinding.CODEC. (What it stands for need not be there: a jigsaw that comes to it finds no pool.)
void Pools::alias(Record& in, std::vector<jg::Alias>& out, u32 deep, std::set<u16>& targets) {
    if (deep > kDeepest) return void(in.no("It is nested deeper than this server reads"));
    const std::string type = in.id("type");
    const std::string_view kind = plain(type);
    const auto target = [&](const std::string& id) {
        const u16 row = row_named(id);
        if (row != kNoPool) targets.insert(row);
        return row;
    };
    if (kind == "direct") {
        const std::string name = in.id("alias"), to = in.id("target");
        if (in.good()) out.push_back({jg::AliasKind::kDirect, word(name), target(to), 0, 0});
    } else if (kind == "random" || kind == "random_group") {
        const bool group = kind == "random_group";
        const std::string name = group ? std::string() : in.id("alias");
        std::vector<jg::AliasEntry> entries;
        const std::vector<i32> weights = read_weighted(in, group ? "groups" : "targets", [&](Record& one, Record::Both data) {
            if (!group) {
                std::string id;
                if (!Record::is_id(data.json, id)) return void(one.no("Not a valid resource location"));
                entries.push_back({target(id), 0, 0});
                return;
            }
            if (!Record::is_list(data.json)) return void(one.no("Not a json array: data"));
            std::vector<jg::Alias> all;
            for (const Record::Both& each : Record::parts(data))
                one.record_of(each, [&](Record& its) { alias(its, all, deep + 1, targets); });
            if (!one.good()) return;
            const u16 first = append_rows(one, r_.files.may(), alias_groups_, std::span<const jg::Alias>(all), kSame);
            entries.push_back({first, static_cast<u16>(all.size()), 0});
        });
        if (!in.good()) return;
        i32 total = 0;
        for (usize i = 0; i < entries.size(); ++i) entries[i].weight = weights[i], total += weights[i];
        const u16 first = append_rows(in, r_.files.may(), alias_entries_, std::span<const jg::AliasEntry>(entries), kSame);
        out.push_back({group ? jg::AliasKind::kRandomGroup : jg::AliasKind::kRandom, group ? kNoWord : word(name), first,
                       static_cast<u16>(entries.size()), total});
    } else {
        in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:worldgen/pool_alias_binding]: " + type);
    }
}

std::string Pools::lacks_from(u16 start, const std::set<u16>& targets) const {
    std::vector<u16> open{start};
    open.insert(open.end(), targets.begin(), targets.end());
    std::vector<bool> been(pools_.size());
    const auto want = [&](u16 row) {
        if (row != kNoPool && !been[row]) open.push_back(row);
    };
    std::string lacks;
    const auto look = [&](const auto& self, u16 of) -> void {
        const jg::Element& e = elements_[of];
        if (lacks.empty()) lacks = lacks_[of];
        if (e.type == jg::ElementType::kList)
            for (u32 i = e.a; i < u32{e.a} + e.children; ++i) self(self, children_[i]);
        if (e.type != jg::ElementType::kSingle && e.type != jg::ElementType::kLegacySingle) return;
        const tpl::Template& t = template_rows_[e.a];
        if (t.palettes == 0) return;
        const tpl::Palette& palette = tpl::kPalettes[t.palette];
        const tpl::Block* const blocks = reinterpret_cast<const tpl::Block*>(tpl::kBlockBytes.data()) + palette.first;
        for (u32 i = 0; i < palette.count; ++i) {
            if (blocks[i].tag == 0) continue;
            const tpl::Tag& tag = tpl::kTags[t.tag + blocks[i].tag - 1u];
            if (tag.kind == tpl::TagKind::kJigsaw) want(row_named(tpl::kNames[tpl::kJigsaws[tag.jigsaw].pool]));
        }
    };
    while (!open.empty() && lacks.empty()) {
        const u16 row = open.back();
        open.pop_back();
        if (been[row]) continue;
        been[row] = true;
        const jg::Pool& pool = pools_[row];
        want(pool.fallback);
        u16 last = 0xFFFF;
        for (u32 i = pool.first; i < pool.first + pool.count; ++i)
            if (pool_elements_[i] != last) look(look, last = pool_elements_[i]);
    }
    return lacks;
}

u16 Pools::structure(Record& in, bool bends, std::string& lacks) {
    jg::Structure row{};
    row.start_pool = pool_of(in, "start_pool");
    row.start_jigsaw = 0xFFFF;
    if (in.has("start_jigsaw_name")) row.start_jigsaw = word(in.id("start_jigsaw_name"));
    row.max_depth = in.whole("size", 0, 20);
    if (const Record::Both at = in.look("start_height"); !at.json) {
        in.no("No key start_height");
    } else if (const ft::Height of = rows_.height(in, at); in.good()) {
        // (A number, or any between two: the row says it itself.)
        const bool fixed = of.min_anchor == ft::Anchor::kAbsolute && of.max_anchor == ft::Anchor::kAbsolute;
        if (of.op == ft::HeightOp::kConstant && of.min_anchor == ft::Anchor::kAbsolute)
            row.start_low = row.start_high = of.min;
        else if (of.op == ft::HeightOp::kUniform && fixed && of.min < of.max)
            row.start_low = of.min, row.start_high = of.max;
        else
            row.height = static_cast<u16>(rows_.keep(in, of) + 1u);
    }
    row.expansion_hack = in.flag("use_expansion_hack");
    if (in.has("project_start_to_heightmap")) {
        const u32 map = in.one_of("project_start_to_heightmap", kHeightmaps);
        namespace wg = proto::gen::worldgen;
        // (NoiseBasedChunkGenerator.iterateNoiseColumn goes by the map's test alone (Types.isOpaque), and of what terrain is made
        // of - a block, a fluid, air - what blocks motion or is a fluid is all that is not air.)
        const bool floor = map == world::heightmap::kOceanFloorWg || map == world::heightmap::kOceanFloor;
        row.heightmap = floor ? wg::kOceanFloorWg : wg::kWorldSurfaceWg;
    }
    // MaxDistance.CODEC: a number for both ways, or {horizontal, vertical}, of which the second is all the height there is.
    if (Record::is_record(in.look("max_distance_from_center").json)) {
        in.within("max_distance_from_center", [&](Record& its) {
            row.max_horizontal = its.whole("horizontal", 1, 128);
            row.max_vertical = its.whole_or("vertical", kMostHeight, 1, kMostHeight);
        });
    } else {
        row.max_horizontal = row.max_vertical = in.whole("max_distance_from_center", 1, 128);
    }
    if (in.good() && row.max_horizontal + (bends ? 12 : 0) > 128)
        in.no("Horizontal structure size including terrain adaptation must not exceed 128");
    // DimensionPadding.CODEC: a number, or {bottom, top} - each of which is as if it were not there where it is wrong.
    if (Record::is_record(in.look("dimension_padding").json)) {
        in.within("dimension_padding", [&](Record& its) {
            const auto lenient = [&](std::string_view key) {
                yyjson_val* const v = its.look(key).json;
                return v && Record::is_number(v) ? std::max(Record::int_of(v), 0) : 0;
            };
            row.pad_bottom = lenient("bottom"), row.pad_top = lenient("top");
        });
    } else {
        row.pad_bottom = row.pad_top = in.whole_or("dimension_padding", 0, 0);
    }
    row.waterlog = in.one_of_or("liquid_settings", kLiquids, 0) == 0;
    std::vector<jg::Alias> all;
    std::set<u16> targets;
    if (in.has("pool_aliases")) in.each("pool_aliases", [&](Record& its) { alias(its, all, 0, targets); });
    if (!in.good()) return 0;
    row.aliases = append_rows(in, r_.files.may(), aliases_, std::span<const jg::Alias>(all), kSame);
    row.alias_count = static_cast<u16>(all.size());
    lacks = lacks_from(row.start_pool, targets);
    const auto same = [&](const jg::Structure& a, const jg::Structure& b) {
        return says(a) == says(b) && std::equal(aliases_.begin() + a.aliases, aliases_.begin() + a.aliases + a.alias_count,
                                                aliases_.begin() + b.aliases, kSame);
    };
    return append_rows(in, r_.files.may(), structures_, std::span<const jg::Structure>(&row, 1), same);
}

}  // namespace server::packs
