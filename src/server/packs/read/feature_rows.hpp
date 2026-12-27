// SPDX-License-Identifier: GPL-3.0-or-later
// The rows of world generation's features while data packs are read (worldgen_features.hpp: ft::), and what makes them of files:
// features, placed features, and all that these are written with - state providers, predicates, rule tests, heights, numbers.
// Whoever reads a kind that names one of these (a biome its features, a pool its elements, a processor its rules) asks here.
//
//     FeatureRows& rows = features_of(r, out);
//     element.placed = rows.placed(record, "feature");
//
// **Rows are appended behind the program's**, which stay where they are: a feature or a placed feature of the jar's has the row
// it always had, whatever a pack says in it, for others point there and the code names some. One that a pack adds has a new one,
// and so has everything that it is made of. When all is read, read_kinds puts the tables in place (put).
//
// **A file is read when somebody first names it**, or when its own reader comes to it, and once: so it does not matter which
// reader is called first. What is wrong with it is said of that file, wherever it was named (Problems::wrong); whoever names it
// is handed a row that places nothing, and need say nothing. A name that there is no file of is the mistake of who says it.
// One that is made of itself is none.
//
// All of it goes by the tags as the server starts with them (Reading::tags): what is generated is the seed's and the place's.
#pragma once

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/float_provider.hpp"
#include "server/packs/int_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/world_rows.hpp"
#include "server/packs/record.hpp"
#include "server/packs/state_provider.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

namespace ft = proto::gen::worldgen::feature;

class FeatureRows {
  public:
    FeatureRows(const Reading& r, Once& out);
    ~FeatureRows();
    FeatureRows(const FeatureRows&) = delete;
    FeatureRows& operator=(const FeatureRows&) = delete;

    // ---- what a field names, as a row. (Where the record is wrong already, or comes to be, it is row 0.)
    // PlacedFeature.CODEC: a name, or one that is written out - a row of its own each time. Of ft::kPlaced.
    u16 placed(Record& in, std::string_view key);
    // ...and of a record that is the one written out (PlacedFeature.DIRECT_CODEC). kNone, and the record says what is wrong.
    u32 written_out(Record& its);
    // PlacedFeature.LIST_CODEC: a tag, a name, one that is written out, or a list of the last two. (`never_empty`:
    // ExtraCodecs.nonEmptyHolderSet, which asks a list and not a tag.)
    std::vector<u16> placed_set(Record& in, std::string_view key, bool never_empty = false);
    std::vector<u16> placed_set(Record& in, const Record::Both& at, bool never_empty = false);
    // Feature.CODEC, the same two ways. Of ft::kFeatures.
    u16 feature(Record& in, std::string_view key);
    // RuleTest.CODEC. Of ft::kRules (worldgen/rules.hpp asks them).
    u16 rule(Record& in, std::string_view key);
    // IntProviders.codec(least, most), HeightProvider.CODEC, FloatProviders.codec(least, most): of ft::kInts, kHeights, kFloats.
    u16 ints(Record& in, std::string_view key, i32 least = INT32_MIN, i32 most = INT32_MAX);
    u16 heights(Record& in, std::string_view key);
    u16 floats(Record& in, std::string_view key, float least = -kMostFloat, float most = kMostFloat);
    // BlockStateProvider.CODEC, BlockPredicate.CODEC: of ft::kProviders, kPredicates.
    u16 provider(Record& in, std::string_view key);
    u16 predicate(Record& in, std::string_view key);
    // RegistryCodecs.holderSet(Registries.BLOCK): every state of the blocks, as a set of ft::kStateSets.
    u16 blocks(Record& in, std::string_view key);
    // BlockState.CODEC
    u16 state(Record& in, std::string_view key);
    u16 state(Record& in, const Record::Both& at);

    // So many placed features may lie one within another: placing them is as deep a call. (Those of the jar's are five at the
    // most: PlacedOracle.)
    static constexpr u32 kDeepest = 64;

    // ---- by name: of the registry worldgen/placed_feature or worldgen/feature, "x:foo". kNone: there is none.
    static constexpr u32 kNone = ~0u;
    u32 placed_named(const std::string& id);
    u32 feature_named(const std::string& id);

    // ---- the readers of the two kinds: every file there is, and what goes by the whole registry - who has which name, what bone
    // meal finds in each.
    void read_features();
    void read_placed();
    // ...and what no file says, by the tags that packs have changed.
    void go_by_tags();

    // A set of block states: a bit a state, as ft::kStateSets has it. What is there already is not there twice.
    using States = std::vector<u8>;
    u16 set(Record& in, const States& states);

    void put(base::LiveRows& rows);

  private:
    void put_meals(base::LiveRows& rows) const;
    void put_same(base::LiveRows& rows) const;
    void jars_say();
    struct Tables;
    struct Predicate;  // one that is being made: a set of states, or a row
    struct Named;      // a registry's: what has become of each name
    class Within;      // one more within another

    u16 none(Record& in, std::string why);
    template <class T>
    u16 add(Record& in, std::vector<T>& table, const T& row, std::string_view what);
    template <class T>
    u32 run(Record& in, std::vector<T>& table, std::span<const T> rows, std::string_view what);

    u16 uniform(Record& in, i32 min, i32 max);
    u16 floats_of(Record& in, const FloatProvider& p);
    u16 provider_of(Record& in, const StateProvider& p);
    Predicate made_of(Record& in, const BlockPredicate& p);
    u16 predicate_of(Record& in, const BlockPredicate& p);
    u16 row_of(Record& in, const Predicate& p);
    States states_of(const NamedSet& blocks);

    u16 placed_at(Record& in, const Record::Both& at);
    u16 feature_at(Record& in, const Record::Both& at);
    bool placed_row(Record& in, ft::Placed& out);                        // PlacedFeature.DIRECT_CODEC
    bool feature_row(Record& in, ft::Feature& out);                      // Feature.DIRECT_CODEC (features.cpp)
    bool modifier(Record& in, ft::Modifier& out);                        // PlacementModifier.CODEC
    static bool place_of(Record& in, const Record::Both& at, i32* out);  // BlockPos.CODEC
    u32 named(Named& of, const std::string& id);
    void need(Named& of, const std::string& id);
    bool is_read_now(const std::string& feature) const;  // it is made of whoever asks

    // features.cpp, tree_features.cpp
    struct Features;
    friend struct Features;

    const Reading& r_;
    Once& out_;
    WorldRows& world_;  // numbers, heights, rule tests, sets of states: what structures are made of as well
    std::string apart_;
    std::string* why_;  // of the file that is being read; `apart_`: whoever asks reads one of its own
    std::unique_ptr<Tables> t_;
    std::unique_ptr<Named> placed_, features_;
    std::map<std::string, u16> provider_of_name_;
    std::vector<u16> placed_of_;  // ft::kPlacedOf
    std::vector<u16> meals_;      // the features of #can_spawn_from_bone_meal, by their rows
    // What each placed feature that has been read says (put_same), by its row; and the one that has just been.
    std::unordered_map<u32, std::string> says_;
    std::string said_;
    bool jars_have_said_ = false;
    u32 deep_ = 0;
};

// Those of this reading, made when they are first asked for.
FeatureRows& features_of(const Reading& r, Once& out);

// ---- what features ask of structures' readers (templates and processors are theirs)
// The row of worldgen::tpl::kTemplates that the template of this name has, or will have when it is first placed.
u32 template_row(const Reading& r, Once& out, Record& in, const std::string& id);
// StructureProcessorType.LIST_CODEC: a name of worldgen/processor_list, or {processors: [...]}, or a list.
ft::ProcessorList processors_of(const Reading& r, Once& out, Record& in, std::string_view key);

}  // namespace server::packs
