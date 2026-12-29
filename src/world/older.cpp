// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/older.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

#include "base/log.hpp"
#include "world/block.hpp"
#include "world/older_rows.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_POI_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_STATS_HPP

namespace world::older {

namespace gen = proto::gen;
namespace reg = proto::reg;
namespace sreg = proto::gen::static_registry;

namespace {

constexpr u32 kKinds = static_cast<u32>(Kind::kCount);
constexpr std::string_view kNamespace = "minecraft:";

// The registries as the jar has them: those of this run (reg::registries) lack the names that a pack's filter has taken away.
namespace jar {
using namespace proto::gen::reg;
constexpr Registry kAll[] = {
#include PROTO_GEN_REGISTRIES_INC
};
}  // namespace jar
constexpr auto& kJar = jar::kAll;
static_assert(std::size(kJar) == reg::kRegistries);

// This version is the one behind the last step that is older than it - whoever moves the server to the next has a step to write
// (tools/mcgen/older.py) before a world can be opened.
consteval bool has_a_step() {
    if (gen::kWorldVersion == rows::kNewest) return true;
    return std::ranges::any_of(rows::kSteps, [](const Step& s) { return s.version == gen::kWorldVersion; });
}
static_assert(has_a_step(), "tools/mcgen/older.py knows nothing of this version: enter it in RELEASES, and --write");
static_assert(std::ranges::is_sorted(rows::kSteps, {}, &Step::version) && rows::kSteps[0].version == kUnsaid);

template <class Names>
void put(Lists& lists, std::string_view registry, const Names& names) {
    Lists::Of& of = lists.of.emplace_back(Lists::Of{registry, {}});
    for (u32 i = 0; i < std::size(names); ++i) of.entries.push_back({names[i], i});
}
template <class Name>
void put(Lists& lists, std::string_view registry, u32 count, Name&& name) {
    Lists::Of& of = lists.of.emplace_back(Lists::Of{registry, {}});
    for (u32 i = 0; i < count; ++i) of.entries.push_back({name(i), i});
}

std::string_view folder(const reg::Registry& r) { return r.key.substr(kNamespace.size()); }

Lists::Of* named(Lists& lists, std::string_view registry) {
    const auto at = std::ranges::find(lists.of, registry, &Lists::Of::registry);
    return at != lists.of.end() ? &*at : nullptr;
}

}  // namespace

Lists of_this_version() {
    Lists l;
    put(l, "block", gen::state::kBlockCount, [](u32 i) { return block_name(i); });
    put(l, "item", gen::item::kCount, [](u32 i) { return item_name(i); });
    put(l, "data_component_type", gen::component::kNames);
    put(l, "entity_type", gen::entity_type::kNames);
    put(l, "block_entity_type", gen::block_entity_type::kNames);
    put(l, "mob_effect", sreg::kMobEffectNames);
    put(l, "potion", sreg::kPotionNames);
    put(l, "sound_event", sreg::kSoundEventNames);
    put(l, "attribute", gen::attribute::kCount, [](u32 i) { return std::string_view(gen::attribute::kInfo[i].name); });
    put(l, "point_of_interest_type", gen::poi::kNames);
    put(l, "fluid", gen::fluid::kNames);
    put(l, "villager_type", gen::villager_type::kNames);
    put(l, "custom_stat", gen::stats::kCustomNames);
    DCHECK(l.of.size() == kKinds);
    for (const reg::Registry& r : kJar) {
        if (&r == &kJar[reg::dimension::kRegistry]) continue;  // (the three are the program's own, and no file of the jar's)
        if (r.names)
            put(l, folder(r), std::span(r.names, r.jar));
        else if (&r == &kJar[reg::worldgen_structure::kRegistry])
            put(l, folder(r), r.jar, worldgen::structure_name);
    }
    l.states.resize(gen::state::kBlockCount);
    for (u32 b = 0; b < gen::state::kBlockCount; ++b)
        for (u32 s = 0; s < block_info(b).state_count; ++s) l.states[b].push_back(block_info(b).first_state + s);
    return l;
}

bool undo(const Step& step, Lists& lists) {
    std::erase_if(lists.of, [&](const Lists::Of& of) { return std::ranges::find(step.came, of.registry) != step.came.end(); });
    for (const Moved& moved : step.moved) {
        Lists::Of* const of = named(lists, moved.registry);
        if (!of) return false;
        const bool blocks = moved.registry == "block";
        std::vector<Lists::Entry> was;
        std::vector<std::vector<u32>> states;
        auto gone = step.gone.begin();
        for (const Run& run : moved.runs) {
            if (run.from != kGoneRun) {
                if (usize{run.from} + run.count > of->entries.size()) return false;
                for (u32 i = run.from; i < u32{run.from} + run.count; ++i) {
                    was.push_back(of->entries[i]);
                    if (blocks) states.push_back(std::move(lists.states[i]));
                }
                continue;
            }
            for (u32 i = 0; i < run.count; ++i) {
                gone = std::find_if(gone, step.gone.end(), [&](const Gone& g) { return g.registry == moved.registry; });
                if (gone == step.gone.end() || blocks) return false;  // (a block that is gone: how many states had it?)
                u32 now = kGone;
                if (!gone->becomes.empty()) {
                    const auto at = std::ranges::find(of->entries, gone->becomes, &Lists::Entry::name);
                    if (at == of->entries.end()) return false;
                    now = at->now;
                }
                was.push_back({gone->name, now});
                ++gone;
            }
        }
        of->entries = std::move(was);
        if (blocks) lists.states = std::move(states);
    }
    for (const Shape& shape : step.shapes) {
        const Lists::Of& blocks = lists.of[static_cast<u32>(Kind::kBlock)];
        const auto at = std::ranges::find(blocks.entries, shape.block, &Lists::Entry::name);
        if (at == blocks.entries.end()) return false;
        std::vector<u32>& states = lists.states[static_cast<usize>(at - blocks.entries.begin())];
        const u32 span = u32{shape.stride} * shape.values;
        if (shape.is >= shape.values || states.size() % span) return false;
        std::vector<u32> was;
        for (u32 i = 0; i < states.size(); ++i)
            if (i / shape.stride % shape.values == shape.is) was.push_back(states[i]);
        states = std::move(was);
    }
    return true;
}

// (tools/mcgen/older.py, Version.names. FNV-1a of each registry, and those one on the other: they may stand in any order.)
u64 sum(const Lists& lists) {
    u64 total = 0;
    for (const Lists::Of& of : lists.of) {
        u64 h = 0xcbf29ce484222325;
        const auto byte = [&](u8 b) { h = (h ^ b) * 0x100000001b3; };
        const auto word = [&](std::string_view s) {
            for (const char c : s) byte(static_cast<u8>(c));
            byte(0);
        };
        word(of.registry);
        for (u32 i = 0; i < of.entries.size(); ++i) {
            std::string_view name = of.entries[i].name;
            if (name.starts_with(kNamespace)) name.remove_prefix(kNamespace.size());
            word(name);
            if (of.registry != "block") continue;
            const usize states = lists.states[i].size();
            byte(static_cast<u8>(states)), byte(static_cast<u8>(states >> 8));
        }
        total += h;
    }
    return total;
}

struct Making {
    static void fill(Numbers::Table& t, u32 count, auto&& now) {
        t.count = count;
        t.number.clear();
        bool same = true;
        for (u32 i = 0; i < count; ++i) same &= now(i) == i;
        if (same) return;
        t.number.resize(count);
        for (u32 i = 0; i < count; ++i) {
            const u32 n = now(i);
            t.number[i] = n == kGone ? Numbers::kNone : static_cast<u16>(n);
        }
    }

    static Numbers numbers(i32 version, const Lists& lists) {
        Numbers n;
        n.version_ = version;
        for (u32 r = 0; r < reg::kRegistries; ++r) {
            n.data_[r].count = kJar[r].jar;
            if (!kJar[r].names) n.data_[r].number.assign(kJar[r].jar, Numbers::kNone);  // (but the structures: below)
        }
        for (u32 k = 0; k < lists.of.size(); ++k) {
            const Lists::Of& of = lists.of[k];
            const auto at = std::ranges::find(kJar, of.registry, folder);
            Numbers::Table& t = k < kKinds ? n.own_[k] : n.data_[at - std::begin(kJar)];
            fill(t, static_cast<u32>(of.entries.size()), [&](u32 i) { return of.entries[i].now; });
        }
        std::vector<u32> states;
        for (const std::vector<u32>& of_a_block : lists.states) states.insert(states.end(), of_a_block.begin(), of_a_block.end());
        fill(n.states_, static_cast<u32>(states.size()), [&](u32 i) { return states[i]; });
        return n;
    }

    // Those of every version there is a step for, the newest first; as far as the steps hold.
    static std::vector<Numbers> all() {
        std::vector<Numbers> made;
        Lists lists = of_this_version();
        for (usize i = std::size(rows::kSteps); i-- > 0;) {
            const Step& step = rows::kSteps[i];
            if (step.version >= gen::kWorldVersion) continue;
            if (!undo(step, lists) || sum(lists) != step.names) {
                LOG_ERROR(
                    "the numbers of Minecraft %.*s cannot be worked out of this version's: no file of it or of one before it is "
                    "read (tools/mcgen/older.py)",
                    static_cast<int>(step.name.size()), step.name.data());
                break;
            }
            made.push_back(numbers(step.version, lists));
        }
        return made;
    }
};

namespace {

// Made when a world is opened, or a file of an older version is first read, by whichever thread that is, and kept for good.
const std::vector<Numbers>& made() {
    static const std::vector<Numbers>& all = *new std::vector<Numbers>(Making::all());
    return all;
}

}  // namespace

bool older_numbers(i32 version, const Numbers*& out) {
    if (version == gen::kWorldVersion) return out = nullptr, true;
    const std::vector<Numbers>& all = made();
    const auto at = std::ranges::find(all, version, &Numbers::version);
    if (at == all.end()) return false;
    out = &*at;
    return true;
}

bool all_worked_out(std::string& err) {
    const auto older = std::ranges::count_if(rows::kSteps, [](const Step& s) { return s.version < gen::kWorldVersion; });
    if (made().size() == static_cast<usize>(older)) return true;
    err =
        "this build cannot work out what the numbers in the files of an older version are now (above), and would take such files "
        "for broken ones: no world is opened";
    return false;
}

std::vector<u16> recipes_26_3(std::span<const u64> keys) {
    std::vector<u16> now;
    u64 sum = 0;
    for (const Run& run : rows::kRecipes26_3)
        for (u32 i = 0; i < run.count; ++i) {
            const u32 n = static_cast<u32>(run.from) + i;
            if (run.from == kGoneRun || n >= keys.size()) return {};
            sum = (sum ^ keys[n]) * 0x100000001b3;
            now.push_back(static_cast<u16>(n));
        }
    if (sum != rows::kRecipeKeys26_3 || now.size() != rows::kRecipeCount26_3) now.clear();
    return now;
}

}  // namespace world::older
