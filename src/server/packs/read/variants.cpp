// SPDX-License-Identifier: GPL-3.0-or-later
// What an animal is one of: `{cow,pig,chicken,frog,cat,wolf,zombie_nautilus}_variant/*.json` (CowVariant.DIRECT_CODEC, and its
// like). To the server a variant is a number, and where it comes: its `spawn_conditions` (SpawnPrioritySelectors), which are
// asked as an animal spawns (entity/variant_choice.hpp). What it looks like is the client's.
#include <algorithm>
#include <map>
#include <memory>
#include <vector>

#include "entity/variant_choice.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "worldgen/spawn_boxes.hpp"

namespace server::packs {

namespace {

using entity::VariantChoice;
using Selector = VariantChoice::Selector;

// All of a kind are asked for each animal that spawns, so there is an end of them (the jar's have eleven at the most).
constexpr usize kMostSelectors = 4096;

// What a kind has in its files beside when it comes: ModelAndTexture - a model of its own and a picture -, the picture alone
// (ClientAsset.ResourceTexture.DEFAULT_FIELD_CODEC), and that of a young one ("baby_asset_id"); or a wolf's six.
struct Looks {
    std::string_view folder;
    entity::VariantsOf kind;
    std::span<const std::string_view> models;  // none: it has no `model`
    bool young;
};
constexpr std::string_view kNormalColdWarm[] = {"normal", "cold", "warm"}, kNormalCold[] = {"normal", "cold"},
                           kNormalWarm[] = {"normal", "warm"};
constexpr Looks kLooks[] = {
    {"cow_variant", entity::kCowVariants, kNormalColdWarm, true},
    {"pig_variant", entity::kPigVariants, kNormalCold, true},
    {"chicken_variant", entity::kChickenVariants, kNormalCold, true},
    {"frog_variant", entity::kFrogVariants, {}, false},
    {"cat_variant", entity::kCatVariants, {}, true},
    {"wolf_variant", entity::kWolfVariants, {}, false},
    {"zombie_nautilus_variant", entity::kNautilusVariants, kNormalWarm, false},
};
static_assert(std::size(kLooks) == entity::kVariantRegistries);

void looks(Record& of, const Looks& kind) {
    if (kind.kind == entity::kWolfVariants) {  // WolfVariant.AssetInfo
        for (const std::string_view age : {"assets", "baby_assets"})
            of.within(age, [](Record& its) { its.id("wild"), its.id("tame"), its.id("angry"); });
        return;
    }
    if (!kind.models.empty()) of.one_of_or("model", kind.models, 0);
    of.id("asset_id");
    if (kind.young) of.id("baby_asset_id");
}

// The sets of biomes and of structures that conditions name, a bit a number: one that is there already is that one.
struct Sets {
    const Reading& r;
    std::vector<u64>& words;
    u32 each;  // words
    std::map<std::vector<u64>, u32> known;

    Sets(const Reading& reading, std::vector<u64>& into, std::string_view registry)
        : r(reading), words(into), each((r.numbers.of(registry).count() + 63) / 64) {}
    // False: the packs have had all the memory there is for them - or one of the numbers is none of the registry's (a tag has
    // them from elsewhere).
    bool of(const std::vector<u32>& numbers, u32& set) {
        std::vector<u64> bits(each);
        if (std::ranges::any_of(numbers, [&](u32 n) { return n >> 6 >= each; })) return false;
        for (const u32 n : numbers) bits[n >> 6] |= u64{1} << (n & 63);
        const auto [at, is_new] = known.try_emplace(std::move(bits), static_cast<u32>(known.size()));
        if (is_new && !r.files.may().keep(usize{each} * 3 * sizeof(u64))) return false;
        if (is_new) words.insert(words.end(), at->first.begin(), at->first.end());
        set = at->second;
        return true;
    }
};

}  // namespace

void read_variants(const Reading& r, Once& out) {
    std::vector<u64> asked;  // the structures that any of them names
    for (const Looks& kind : kLooks) {
        if (!r.wants(kind.folder)) continue;
        const Numbers::Of& variants = r.numbers.of(kind.folder);
        auto choice = std::make_shared<VariantChoice>();
        Sets biomes(r, choice->biomes, "worldgen/biome"), structures(r, choice->structures, "worldgen/structure");
        choice->biome_words = biomes.each, choice->structure_words = structures.each;
        asked.resize(structures.each);
        r.each(kind.folder, [&](const Element& e, std::string& why) {
            Record variant(r, e, why);
            looks(variant, kind);
            const usize before = choice->selectors.size();
            const u32 number = variants.find(e.id);
            // SpawnPrioritySelectors.CODEC: of each when it holds - always, where that is not said - and how much it counts.
            variant.each("spawn_conditions", [&](Record& selector) {
                Selector its{selector.whole("priority"), static_cast<u16>(number), Selector::kAlways, 0, 0.0, 0.0};
                bool room = r.files.may().step(1);
                selector.within_if_there("condition", [&](Record& when) {  // SpawnCondition.CODEC
                    const std::string type = when.id("type");
                    if (type == "minecraft:biome") {
                        its.when = Selector::kBiome;
                        const std::vector<u32> of = when.entries("biomes", "worldgen/biome");
                        room = room && biomes.of(of, its.set);
                    } else if (type == "minecraft:structure") {
                        its.when = Selector::kStructure;
                        const std::vector<u32> of = when.entries("structures", "worldgen/structure");
                        room = room && structures.of(of, its.set);
                        for (const u32 n : of)
                            if (room) asked[n >> 6] |= u64{1} << (n & 63);
                    } else if (type == "minecraft:moon_brightness") {
                        its.when = Selector::kMoon;
                        const Record::Range range = when.range("range");
                        its.least = range.min, its.most = range.max;
                    } else if (when.good()) {
                        when.no("Unknown registry key in minecraft:spawn_condition_type: " + type);
                    }
                });
                if (selector.good() && (!room || choice->selectors.size() == kMostSelectors))
                    selector.no("There are more conditions of a " + std::string(kind.folder) + " than there is room for");
                if (selector.good()) choice->selectors.push_back(its);
            });
            if (!variant.good()) choice->selectors.resize(before);
            return variant.good();
        });
        r.not_empty(kind.folder);
        // PriorityProvider.UnpackedEntry.HIGHEST_PRIORITY_FIRST: a list's sort keeps the order of what is equal.
        std::ranges::stable_sort(choice->selectors, std::ranges::greater{}, &Selector::priority);
        out.rows.point(entity::variant_choice[kind.kind], std::shared_ptr<const VariantChoice>(std::move(choice)));
    }
    if (!out.again && std::ranges::any_of(asked, [](u64 word) { return word != 0; }))
        out.rows.point(worldgen::structures_asked, std::make_shared<const std::vector<u64>>(std::move(asked)));
}

}  // namespace server::packs
