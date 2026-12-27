// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/feature_rows.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iterator>
#include <utility>

#include "base/bits.hpp"
#include "proto/identifier.hpp"
#include "server/packs/json.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/read/feature_tables.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"
#include "world/chunk.hpp"
#include "worldgen/props.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

namespace {

namespace wg = proto::gen::worldgen;

constexpr std::string_view kDirections[] = {"down", "up", "north", "south", "west", "east"};  // Direction.CODEC, by ordinal
constexpr std::string_view kPlacedFolder = "worldgen/placed_feature", kFeatureFolder = "worldgen/feature";
constexpr u32 kSetBytes = ft::kStateSetBytes;

bool states_has(const FeatureRows::States& s, u32 state) { return s[state >> 3] >> (state & 7) & 1; }
void states_add(FeatureRows::States& s, u32 state) { s[state >> 3] = static_cast<u8>(s[state >> 3] | 1u << (state & 7)); }
FeatureRows::States every_state() {
    FeatureRows::States all(kSetBytes, 0xFF);
    if (world::state::kCount % 8 != 0) all.back() = static_cast<u8>((1u << (world::state::kCount % 8)) - 1);
    return all;
}
template <class F>
FeatureRows::States states_where(F&& holds) {
    FeatureRows::States out(kSetBytes, 0);
    for (u32 s = 0; s < world::state::kCount; ++s)
        if (holds(static_cast<world::BlockState>(s))) states_add(out, s);
    return out;
}

// The tags of blocks and of fluids that this is read by are not all what the jar's are.
bool tags_differ(const Reading& r) {
    const auto differ = [&](std::string_view registry) {
        return !std::ranges::equal(r.tags().of(registry), proto::Tags::of_the_jar().of(registry));
    };
    return r.changed_tags && (differ("minecraft:block") || differ("minecraft:fluid"));
}
// Whether there is anything to read of all this: a pack has a file of one of the kinds, or has changed a tag that one of the
// jar's names - or that the code of a feature does, which no file says: then all of it is read, by the tags as they are.
bool wanted(const Reading& r) {
    return r.wants(kFeatureFolder) || r.wants(kPlacedFolder) || r.wants("worldgen/block_state_provider") || tags_differ(r);
}

}  // namespace

// ---------------------------------------------------------------------------- the tables

FeatureRows::Tables::Tables() {
#define COPY(member, table) member.assign(std::begin(ft::table), std::end(ft::table));
    FEATURE_TABLES(COPY)
#undef COPY
    for (const auto& row : ft::kFixedPositions) positions.push_back({row[0], row[1], row[2]});
}

void FeatureRows::put(base::LiveRows& rows) {
    put_meals(rows);
#define TAKE(member, table) rows.take(ft::table, std::move(t_->member));
    FEATURE_TABLES(TAKE)
#undef TAKE
    rows.take(ft::kFixedPositions, std::move(t_->positions));
    rows.take(ft::kPlacedOf, std::move(placed_of_));
}

// What of each placed feature bone meal may grow by itself (ft::kPlacedMeal): PlacedFeature.getFeatures - its feature, and those
// of what that is made of (Feature.getSubFeatures, which six types have) -, and of them the ones in #can_spawn_from_bone_meal.
void FeatureRows::put_meals(base::LiveRows& rows) const {
    // (Features of features of features: vanilla walks them all at every handful, and here a list has an end.)
    constexpr usize kMost = 4096, kMostOfAll = usize{1} << 22;
    const std::vector<ft::Placed>& placed = t_->placed;
    std::vector<std::vector<u16>> of(placed.size());
    std::vector<bool> known(placed.size());
    const auto list = [&](auto&& self, u32 row) -> const std::vector<u16>& {
        if (known[row]) return of[row];
        known[row] = true;
        std::vector<u16> its;
        const u16 feature = placed[row].feature;
        const ft::Feature& f = t_->features[feature];
        if (std::ranges::binary_search(meals_, feature)) its.push_back(feature);
        const auto add = [&](u32 more) {
            if (more >= placed.size()) return;
            const std::vector<u16>& all = self(self, more);
            its.insert(its.end(), all.begin(),
                       all.begin() + static_cast<std::ptrdiff_t>(std::min(all.size(), kMost - std::min(its.size(), kMost))));
        };
        using Type = ft::FeatureType;
        switch (f.type) {
            case Type::kRandomSelector:
                for (u32 i = f.a; i < f.a + f.b; ++i) add(t_->chances[i].placed);
                add(f.c);
                break;
            case Type::kSimpleRandomSelector:
            case Type::kSequence:
            case Type::kOverlay:
                for (u32 i = f.a; i < f.a + f.b; ++i) add(t_->placed_lists[i]);
                break;
            case Type::kWeightedRandomSelector:
                for (u32 i = f.a; i < f.a + f.b; ++i) add(t_->weighted[i].value);
                break;
            case Type::kRandomBooleanSelector: add(f.a), add(f.b); break;
            default: break;
        }
        return of[row] = std::move(its);
    };
    std::vector<u16> all(std::begin(ft::kMealFeatures), std::end(ft::kMealFeatures));
    std::vector<ft::MealList> lists(placed.size());
    std::map<std::vector<u16>, u32> at;
    for (u32 row = 0; row < placed.size(); ++row) {
        const std::vector<u16>& its = list(list, row);
        if (its.empty() || all.size() + its.size() > kMostOfAll) continue;
        const auto [first, fresh] = at.try_emplace(its, static_cast<u32>(all.size()));
        if (fresh) all.insert(all.end(), its.begin(), its.end());
        lists[row] = {first->second, static_cast<u32>(its.size())};
    }
    rows.take(ft::kMealFeatures, std::move(all)), rows.take(ft::kPlacedMeal, std::move(lists));
}

FeatureRows& features_of(const Reading& r, Once& out) {
    if (!out.features) out.features = std::make_shared<FeatureRows>(r, out);
    return *out.features;
}

// A registry of which one names another: which row each entry has, and what has become of its file.
struct FeatureRows::Named {
    enum Is : u8 { kUnread, kReading, kRead };
    struct At {
        u32 row = 0;
        Is is = kUnread;
        u8 deep = 0;  // how many features one within another it comes to
    };
    std::string_view folder;
    std::unordered_map<std::string, At> of;
};

class FeatureRows::Within {
  public:
    Within(FeatureRows& of, Record& in) : of_(of) {
        // (As a file is read: every kind of thing within another, and the files that name one another, together.)
        if (++of_.deep_ > 4 * kDeepest) in.no("It is nested deeper than this server reads");
    }
    ~Within() { --of_.deep_; }
    Within(const Within&) = delete;
    Within& operator=(const Within&) = delete;

  private:
    FeatureRows& of_;
};

FeatureRows::FeatureRows(const Reading& r, Once& out)
    : r_(r),
      out_(out),
      why_(&apart_),
      t_(std::make_unique<Tables>()),
      placed_(std::make_unique<Named>()),
      features_(std::make_unique<Named>()) {
    placed_->folder = kPlacedFolder, features_->folder = kFeatureFolder;
    // Where no pack has a word in it - by a file of these kinds, a tag that one names, or a state provider -, what the jar has of
    // them is what the program's rows say, and is not read.
    const auto known = wanted(r) ? Named::kUnread : Named::kRead;
    for (const ft::NamedFeature& f : ft::kNamedFeatures) features_->of[std::string(f.name)] = {f.feature, known};
    for (u32 row = 0; row < std::size(ft::kPlacedNames); ++row)
        if (!ft::kPlacedNames[row].empty()) placed_->of[std::string(ft::kPlacedNames[row])] = {row, known};
    constexpr u8 kOfTheJar = 8;  // (what is not read again)
    t_->depth_of_feature.assign(t_->features.size(), kOfTheJar), t_->depth_of_placed.assign(t_->placed.size(), kOfTheJar);
    std::vector<bool> by_tags(ft::kStateSetCount);  // (those are never another's: go_by_tags)
    for (const ft::TagSet& its : ft::kTagSets) by_tags[its.set] = true;
    for (u32 set = 0; set < t_->sets.size() / kSetBytes; ++set)
        if (!by_tags[set])
            set_of_.try_emplace(std::string(reinterpret_cast<const char*>(&t_->sets[usize{set} * kSetBytes]), kSetBytes),
                                static_cast<u16>(set));
    // What the rows of packs have in common: whatever stands somewhere stays there by its block's own rule.
    t_->by_rule = static_cast<u16>(t_->survive.size());
    t_->survive.push_back({ft::SurviveOp::kByRule, 0, 0, 0});
    t_->nothing = static_cast<u16>(t_->features.size());
    t_->features.push_back({ft::FeatureType::kNoOp, true, 0, 0, 0});
    t_->depth_of_feature.push_back(0);
    // The row of each entry of worldgen/placed_feature, by its number; and of the features that a tag has bone meal grow. (Of a
    // pack's there is a row from here on, though its file has not been read.)
    const auto nowhere = static_cast<u16>(t_->placed.size());  // (an entry that a world has a number of, and no pack any more)
    t_->placed.push_back({t_->nothing, 0, 0, true, true}), t_->placed_names.emplace_back(), t_->depth_of_placed.push_back(0);
    placed_of_.assign(std::begin(ft::kPlacedOf), std::end(ft::kPlacedOf));
    const Numbers::Of &placed = r.numbers.of(kPlacedFolder), &features = r.numbers.of(kFeatureFolder);
    for (u32 n = static_cast<u32>(placed_of_.size()); n < placed.count(); ++n)
        if (const u32 row = named(*placed_, std::string(placed.name(n))); row <= kMostRows)
            placed_of_.push_back(static_cast<u16>(row));
        else
            placed_of_.push_back(nowhere);
    if (const proto::Tags::Tag* const tag =
            r.tags().find("minecraft:" + std::string(kFeatureFolder), "minecraft:can_spawn_from_bone_meal"))
        for (const u32 n : tag->members)
            if (const u32 row = named(*features_, std::string(features.name(n))); row <= kMostRows)
                meals_.push_back(static_cast<u16>(row));
    std::ranges::sort(meals_);
}
FeatureRows::~FeatureRows() = default;

u16 FeatureRows::none(Record& in, std::string why) { return in.no(std::move(why)), u16{0}; }

// ---------------------------------------------------------------------------- numbers

u16 FeatureRows::ints(Record& in, std::string_view key, i32 least, i32 most) {
    IntProvider p;
    if (!read_int_provider(r_, in, key, *why_, p)) return 0;
    // IntProviders.validate
    if (p.least() < least)
        return none(
            in, "Value provider too low: " + std::to_string(least) + " [" + std::to_string(p.least()) + "]: " + std::string(key));
    if (p.most() > most)
        return none(
            in, "Value provider too high: " + std::to_string(most) + " [" + std::to_string(p.most()) + "]: " + std::string(key));
    return ints_of(in, p);
}

u16 FeatureRows::ints_of(Record& in, const IntProvider& p) {
    using P = IntProvider;
    ft::Int row{ft::IntOp::kConstant, p.min, p.max, 0, 0.0f, 0.0f};
    switch (p.kind) {
        case P::kConstant: row.b = 0; break;
        case P::kUniform: row.op = ft::IntOp::kUniform; break;
        case P::kBiasedToBottom: row.op = ft::IntOp::kBiasedToBottom; break;
        case P::kVeryBiasedToBottom: row.op = ft::IntOp::kVeryBiasedToBottom; break;
        case P::kTrapezoid: row.op = ft::IntOp::kTrapezoid, row.c = p.plateau; break;
        case P::kClampedNormal: row.op = ft::IntOp::kClampedNormal, row.fa = p.mean, row.fb = p.deviation; break;
        case P::kClamped: row.op = ft::IntOp::kClamped, row.c = ints_of(in, p.terms.front()); break;
        case P::kWeightedList: {
            std::vector<ft::Entry> entries;
            for (usize i = 0; i < p.terms.size(); ++i)
                entries.push_back({ints_of(in, p.terms[i]), p.weights[i] - (i ? p.weights[i - 1] : 0)});
            row = {ft::IntOp::kWeightedList,
                   static_cast<i32>(run<ft::Entry>(in, t_->int_entries, entries, "numbers")),
                   static_cast<i32>(entries.size()),
                   p.weights.back(),
                   0.0f,
                   0.0f};
            break;
        }
    }
    // A number is drawn below what an int counts, or vanilla ends in an exception as it is drawn. Here that is said now.
    if (!p.drawable())
        return none(
            in,
            "No number can be drawn of it: its ends are further apart than an int counts, or its plateau lies outside of them");
    const std::array<u32, 6> key{static_cast<u32>(row.op), static_cast<u32>(row.a),    static_cast<u32>(row.b),
                                 static_cast<u32>(row.c),  std::bit_cast<u32>(row.fa), std::bit_cast<u32>(row.fb)};
    if (const auto at = t_->int_of.find(key); at != t_->int_of.end()) return at->second;
    const u16 at = add(in, t_->ints, row, "numbers");
    if (in.good()) t_->int_of.emplace(key, at);
    return at;
}
u16 FeatureRows::uniform(Record& in, i32 min, i32 max) {
    IntProvider p;
    p.kind = IntProvider::kUniform, p.min = min, p.max = max;
    return ints_of(in, p);
}

u16 FeatureRows::floats(Record& in, std::string_view key, float least, float most) {
    const FloatProvider p = read_float_provider(in, key, least, most);
    return in.good() ? floats_of(in, p) : u16{0};
}
u16 FeatureRows::floats_of(Record& in, const FloatProvider& p) {
    constexpr ft::FloatOp kOps[] = {ft::FloatOp::kConstant, ft::FloatOp::kUniform, ft::FloatOp::kClampedNormal,
                                    ft::FloatOp::kTrapezoid};
    return add(in, t_->floats, ft::Float{kOps[p.kind], p.v[0], p.v[1], p.v[2], p.v[3]}, "numbers");
}

u16 FeatureRows::heights(Record& in, std::string_view key) {
    if (!in.has(key)) return none(in, "No key " + std::string(key));
    return heights_of(in, {in.json(key), in.tag(key)});
}
u16 FeatureRows::heights_of(Record& in, const Record::Both& at) {
    using Anchor = BlockPredicate::Anchor;
    static constexpr ft::Anchor kHow[] = {ft::Anchor::kAbsolute, ft::Anchor::kAboveBottom, ft::Anchor::kBelowTop,
                                          ft::Anchor::kSeaLevel};
    const Within deeper(*this, in);
    if (!in.good()) return 0;
    ft::Height row{ft::HeightOp::kConstant, 0, 0, 0, ft::Anchor::kAbsolute, ft::Anchor::kAbsolute};
    // "Codec.either(VerticalAnchor.CODEC, ...dispatch(...))"
    if (Anchor constant; read_anchor(r_, at, constant)) {
        row.min = constant.at, row.min_anchor = kHow[constant.from];
        return add(in, t_->heights, row, "heights");
    }
    Record its(r_, at.json, at.tag, *why_);
    static constexpr std::string_view kKinds[] = {"minecraft:constant",         "minecraft:uniform",
                                                  "minecraft:biased_to_bottom", "minecraft:very_biased_to_bottom",
                                                  "minecraft:trapezoid",        "minecraft:weighted_list"};
    static constexpr ft::HeightOp kOps[] = {ft::HeightOp::kConstant,       ft::HeightOp::kUniform,
                                            ft::HeightOp::kBiasedToBottom, ft::HeightOp::kVeryBiasedToBottom,
                                            ft::HeightOp::kTrapezoid,      ft::HeightOp::kWeightedList};
    const std::string type = its.id("type");
    const auto* const kind = std::ranges::find(kKinds, type);
    if (its.good() && kind == std::end(kKinds)) its.no("Unknown registry key in minecraft:height_provider_type: " + type);
    if (!its.good()) return none(in, *why_);
    row.op = kOps[kind - kKinds];
    const auto anchor = [&](std::string_view key, i32& by, ft::Anchor& how) {
        Anchor a;
        if (!its.has(key)) return void(its.no("No key " + std::string(key)));
        if (!read_anchor(r_, {its.json(key), its.tag(key)}, a))
            return void(its.no("Not one of absolute, above_bottom, below_top, relative_to_sea_level, from -2032 to 2031: " +
                               std::string(key)));
        by = a.at, how = kHow[a.from];
    };
    switch (row.op) {
        case ft::HeightOp::kConstant: anchor("value", row.min, row.min_anchor); break;
        case ft::HeightOp::kWeightedList: {
            std::vector<ft::Entry> entries;
            const std::vector<i32> weights = read_weighted(
                its, "distribution", [&](Record& one, Record::Both data) { entries.push_back({heights_of(one, data), 0}); });
            i32 total = 0;
            for (usize i = 0; i < weights.size() && i < entries.size(); ++i) entries[i].weight = weights[i], total += weights[i];
            row.min = static_cast<i32>(run<ft::Entry>(its, t_->height_entries, entries, "heights"));
            row.max = static_cast<i32>(entries.size()), row.inner = total;
            break;
        }
        default:
            anchor("min_inclusive", row.min, row.min_anchor), anchor("max_inclusive", row.max, row.max_anchor);
            if (row.op == ft::HeightOp::kTrapezoid) row.inner = its.whole_or("plateau", 0);
            if (row.op == ft::HeightOp::kBiasedToBottom || row.op == ft::HeightOp::kVeryBiasedToBottom)
                row.inner = its.whole_or("inner", 1, 1);
            // (How far its ends are apart is known in a world alone; none is higher than 4064. Of a plateau that lies further
            // outside of them than they are apart vanilla draws a number below nought, which is an exception.)
            if (row.op == ft::HeightOp::kTrapezoid && row.inner < 0)
                its.no("A plateau below nought is not read by this server: " + std::to_string(row.inner));
            break;
    }
    return its.good() ? add(in, t_->heights, row, "heights") : none(in, *why_);
}

// ---------------------------------------------------------------------------- sets of block states

FeatureRows::States FeatureRows::states_of(const NamedSet& blocks) {
    States out(kSetBytes, 0);
    for (const u16 b : blocks.members) {
        const world::BlockInfo& info = world::block_info(b);
        for (u32 s = info.first_state; s < world::state::kCount && world::block_of(static_cast<world::BlockState>(s)) == b; ++s)
            states_add(out, s);
    }
    return out;
}
u16 FeatureRows::set(Record& in, const States& states) {
    if (!in.good() || !r_.files.may().step(kSetBytes / 64)) return none(in, "it takes more work than is done for data packs");
    std::string bytes(reinterpret_cast<const char*>(states.data()), kSetBytes);
    if (const auto at = set_of_.find(bytes); at != set_of_.end()) return at->second;
    const usize number = t_->sets.size() / kSetBytes;
    if (number > kMostRows) return none(in, "There are more sets of blocks than there is room for");
    if (!r_.files.may().keep(2 * kSetBytes)) return none(in, "there is more of it than is kept");
    t_->sets.insert(t_->sets.end(), states.begin(), states.end());
    set_of_.emplace(std::move(bytes), static_cast<u16>(number));
    return static_cast<u16>(number);
}
u16 FeatureRows::blocks(Record& in, std::string_view key) {
    const NamedSet its = read_set(r_, in, key, "block", proto::Tags::Use::kAsked);
    return in.good() ? set(in, states_of(its)) : u16{0};
}
u16 FeatureRows::state(Record& in, std::string_view key) {
    return in.has(key) ? state(in, {in.json(key), in.tag(key)}) : none(in, "No key " + std::string(key));
}
u16 FeatureRows::state(Record& in, const Record::Both& at) {
    world::BlockState out = world::kAir;
    if (!block_state_of(at.tag, out))
        in.no("No block state: " + std::string(yyjson_is_str(at.json) ? text_of(at.json) : "it names no block there is"));
    return out;
}

// ---------------------------------------------------------------------------- predicates

// What asks nothing but which state is at a place is a set, and so is whatever is put together of such of one place: `not`,
// `any_of` and `all_of` over them (as tools/mcgen/gen_features.py has it).
struct FeatureRows::Predicate {
    bool is_set = false;
    i8 at[3] = {0, 0, 0};
    States states;
    ft::Predicate row{};
};

FeatureRows::Predicate FeatureRows::made_of(Record& in, const BlockPredicate& p) {
    using P = BlockPredicate;
    using Op = ft::PredicateOp;
    Predicate out;
    for (u32 i = 0; i < 3; ++i) out.at[i] = static_cast<i8>(p.offset[i]);
    out.row.dx = out.at[0], out.row.dy = out.at[1], out.row.dz = out.at[2];
    if (!r_.files.may().step(kSetBytes / 8)) return in.no("it takes more work than is done for data packs"), out;
    const auto where = [&](auto&& holds) { out.is_set = true, out.states = states_where(holds); };
    switch (p.kind) {
        case P::kTrue: out.is_set = true, out.states = every_state(); break;
        case P::kMatchingBlocks:
        case P::kMatchingBlockTag: out.is_set = true, out.states = states_of(p.set); break;
        case P::kMatchingFluids:
            where([&](world::BlockState s) { return p.set.has(world::fluid_type(world::fluid_of(s))); });
            break;
        case P::kSolid: where([](world::BlockState s) { return world::is_solid(s); }); break;
        case P::kReplaceable: where([](world::BlockState s) { return world::is_replaceable(s); }); break;
        case P::kHasSturdyFace: where([&](world::BlockState s) { return world::face_sturdy(s, p.direction); }); break;
        case P::kNot: {
            Predicate inner = made_of(in, p.terms.front());
            if (inner.is_set) {
                out = std::move(inner);
                const States all = every_state();
                for (u32 i = 0; i < kSetBytes; ++i) out.states[i] = static_cast<u8>(~out.states[i] & all[i]);
                break;
            }
            out.row.op = Op::kNot, out.row.a = row_of(in, inner);
            break;
        }
        case P::kAllOf:
        case P::kAnyOf: {
            std::vector<Predicate> inner;
            for (const BlockPredicate& t : p.terms) {
                inner.push_back(made_of(in, t));
                if (!in.good()) return out;
            }
            const bool all = p.kind == P::kAllOf;
            if (!inner.empty() && std::ranges::all_of(inner, [&](const Predicate& i) {
                    return i.is_set && std::ranges::equal(i.at, inner.front().at);
                })) {
                out = std::move(inner.front());
                for (usize k = 1; k < inner.size(); ++k)
                    for (u32 i = 0; i < kSetBytes; ++i)
                        out.states[i] =
                            static_cast<u8>(all ? out.states[i] & inner[k].states[i] : out.states[i] | inner[k].states[i]);
                break;
            }
            std::vector<u16> rows;
            for (const Predicate& i : inner) rows.push_back(row_of(in, i));
            out.row.op = all ? Op::kAllOf : Op::kAnyOf;
            out.row.a = run<u16>(in, t_->predicate_lists, rows, "predicates"), out.row.b = static_cast<u32>(rows.size());
            break;
        }
        case P::kInsideWorldBounds: out.row.op = Op::kInsideWorld; break;
        case P::kVolumeMatch:
            out.row.op = Op::kVolume, out.row.a = row_of(in, made_of(in, p.terms.front()));
            for (u32 i = 0; i < 3; ++i) out.row.to[i] = static_cast<i8>(p.most[i]);
            break;
        case P::kHeightRange:  // (BlockPredicate::Anchor::From has the order of ft::Anchor)
            out.row.op = Op::kHeightRange, out.row.a = static_cast<u32>(p.low.at), out.row.b = static_cast<u32>(p.high.at);
            out.row.to[0] = static_cast<i8>(p.low.from), out.row.to[1] = static_cast<i8>(p.high.from);
            break;
        case P::kWouldSurvive: out.row.op = Op::kWouldSurvive, out.row.a = t_->by_rule, out.row.b = p.state; break;
        case P::kUnobstructed: out.row.op = Op::kUnobstructed; break;
        case P::kMatchingBiomes: {
            static_assert(sizeof(u64) == sizeof p.set.bits[0]);
            out.row.op = Op::kBiomeIn, out.row.b = static_cast<u32>(p.set.bits.size());
            out.row.a = run<u64>(in, t_->predicate_biomes, p.set.bits, "sets of biomes");
            break;
        }
    }
    return out;
}
u16 FeatureRows::row_of(Record& in, const Predicate& p) {
    if (!p.is_set) return add(in, t_->predicates, p.row, "predicates");
    const u16 number = set(in, p.states);
    const std::array<i32, 4> key{p.at[0], p.at[1], p.at[2], number};
    if (const auto at = t_->predicate_of.find(key); at != t_->predicate_of.end()) return at->second;
    const u16 at = add(in, t_->predicates,
                       ft::Predicate{ft::PredicateOp::kStateIn, p.at[0], p.at[1], p.at[2], number, 0, {0, 0, 0}}, "predicates");
    if (in.good()) t_->predicate_of.emplace(key, at);
    return at;
}
u16 FeatureRows::predicate_of(Record& in, const BlockPredicate& p) {
    const Predicate made = made_of(in, p);
    return in.good() ? row_of(in, made) : u16{0};
}
u16 FeatureRows::predicate(Record& in, std::string_view key) {
    BlockPredicate p;
    return read_block_predicate(r_, in, key, *why_, p) ? predicate_of(in, p) : u16{0};
}

// ---------------------------------------------------------------------------- state providers

namespace {

// Whether a provider has a state of its own at every place; else what stands there may be what somebody is given.
bool always_gives(const StateProvider& p) {
    using P = StateProvider;
    switch (p.kind) {
        case P::kRuleBased: return false;
        case P::kRandomBlock: return !p.blocks.members.empty();
        case P::kWeighted: return !p.states.empty();
        case P::kRotated:
        case P::kRandomizedInt:
        case P::kCopyProperties: return always_gives(p.terms.front());
        default: return true;
    }
}

// Every state that a provider can come to give of itself - and not what stands there, which it leaves where it has none. False:
// that is not to be said, for it goes by what stands there.
bool outcomes(const StateProvider& p, std::vector<u16>& out) {
    using P = StateProvider;
    switch (p.kind) {
        case P::kSimple: out.push_back(p.state); break;
        case P::kWeighted:
        case P::kNoise:
        case P::kDualNoise: out.insert(out.end(), p.states.begin(), p.states.end()); break;
        case P::kNoiseThreshold:
            out.push_back(p.state);
            out.insert(out.end(), p.states.begin(), p.states.end()), out.insert(out.end(), p.high.begin(), p.high.end());
            break;
        case P::kRandomBlock:
            for (const u16 b : p.blocks.members) out.push_back(static_cast<u16>(world::block_info(b).default_state));
            break;
        case P::kRuleBased:
            for (const StateProvider& t : p.terms)
                if (!outcomes(t, out)) return false;
            break;
        case P::kCopyProperties: return false;
        case P::kRotated:
        case P::kRandomizedInt: {
            std::vector<u16> inner;
            if (!outcomes(p.terms.front(), inner)) return false;
            for (const u16 s : inner) {
                if (p.kind == P::kRotated) {
                    for (u32 d = 0; d < 6; ++d) out.push_back(worldgen::prop::turned_to(s, d));
                    continue;
                }
                const u32 block = world::block_of(s), n = world::block_property_count(block);
                out.push_back(s);
                for (u32 i = 0; i < n; ++i)
                    if (const world::BlockProperty q = world::block_property(block, i); q.name == p.property)
                        for (u32 v = 0; v < q.values.size(); ++v) out.push_back(world::with_property(s, p.property, v));
            }
            break;
        }
    }
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

// RandomizedIntStateProvider.findProperty: a property of that name that is an IntegerProperty.
bool number_property(u32 block, std::string_view name, world::BlockProperty& out) {
    for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
        out = world::block_property(block, i);
        if (out.name == name && out.values.front().find_first_not_of("0123456789") == std::string_view::npos) return true;
    }
    return false;
}

}  // namespace

u16 FeatureRows::provider_of(Record& in, const StateProvider& p) {
    using P = StateProvider;
    using Op = ft::ProviderOp;
    const Within deeper(*this, in);
    if (!in.good()) return 0;
    const auto states = [&](std::span<const world::BlockState> all) {
        if (!r_.files.may().keep(all.size_bytes())) in.no("there is more of it than is kept");
        const u32 first = static_cast<u32>(t_->provider_states.size());
        t_->provider_states.insert(t_->provider_states.end(), all.begin(), all.end());
        return first;
    };
    const auto few = [&](usize n) {
        if (n > kMostRows) in.no("There are more states in it than this server draws from");
        return static_cast<u16>(n);
    };
    const auto layers = [&](const std::vector<worldgen::Layer>& all) {
        std::vector<ft::ProviderLayer> rows;
        for (const worldgen::Layer& l : all) {
            ft::ProviderLayer& to = rows.emplace_back();
            to.frequency = l.frequency, to.amplitude = l.amplitude;
            to.offsets[0] = l.noise.offset_x, to.offsets[1] = l.noise.offset_y, to.offsets[2] = l.noise.offset_z;
            static_assert(sizeof to.perms == 256);
            std::copy_n(l.noise.perms, 256, to.perms);
        }
        return static_cast<u16>(run<ft::ProviderLayer>(in, t_->provider_layers, rows, "layers of noise"));
    };
    ft::Provider row{Op::kSimple, 0, 0, 0, 0};
    switch (p.kind) {
        case P::kSimple: {
            row.a = p.state;
            if (const auto at = t_->simple_of.find(p.state); at != t_->simple_of.end()) return at->second;
            const u16 at = add(in, t_->providers, row, "state providers");
            if (in.good()) t_->simple_of.emplace(p.state, at);
            return at;
        }
        case P::kWeighted: {
            std::vector<ft::Entry> entries;
            for (usize i = 0; i < p.states.size(); ++i)
                entries.push_back({p.states[i], p.weights[i] - (i ? p.weights[i - 1] : 0)});
            row = {Op::kWeighted, run<ft::Entry>(in, t_->provider_entries, entries, "states"), static_cast<u32>(entries.size()),
                   static_cast<u32>(p.weights.back()), 0};
            break;
        }
        case P::kCopyProperties: row = {Op::kCopyProperties, provider_of(in, p.terms.front()), 0, 0, 0}; break;
        case P::kRandomBlock: {
            std::vector<world::BlockState> all;
            for (const u16 b : p.blocks.members)
                all.push_back(static_cast<world::BlockState>(world::block_info(b).default_state));
            row = {Op::kRandomBlock, states(all), static_cast<u32>(all.size()), 0, 0};
            break;
        }
        case P::kRotated: {
            const u16 inner = provider_of(in, p.terms.front());
            std::vector<u16> all;
            std::vector<ft::Rotation> rows;
            // (One that is not among these is turned as it is given: worldgen/feature.cpp.)
            if (outcomes(p.terms.front(), all))
                for (const u16 s : all) {
                    ft::Rotation& to = rows.emplace_back();
                    to.state = s;
                    for (u32 d = 0; d < 6; ++d) to.to[d] = worldgen::prop::turned_to(s, d);
                }
            row = {Op::kRotated, inner, run<ft::Rotation>(in, t_->rotations, rows, "states that are turned"),
                   static_cast<u32>(rows.size()), static_cast<u32>(p.direction + 1)};
            break;
        }
        case P::kRandomizedInt: {
            const u16 inner = provider_of(in, p.terms.front());
            std::vector<u16> all;
            if (!outcomes(p.terms.front(), all)) all.clear();
            // What stands there may be what is given, where a provider goes by it or has nothing of its own to give.
            if (all.empty() || !always_gives(p.terms.front())) {
                all.clear();
                world::BlockProperty q;
                for (u32 b = 0; b < proto::gen::tag::block::kEntries; ++b)
                    if (number_property(b, p.property, q)) {
                        const u32 first = world::block_info(b).first_state;
                        for (u32 s = first; s < world::state::kCount && world::block_of(static_cast<u16>(s)) == b; ++s)
                            all.push_back(static_cast<u16>(s));
                    }
                std::ranges::sort(all);
            }
            std::vector<ft::IntStates> rows;
            for (const u16 s : all) {
                world::BlockProperty q;
                if (!number_property(world::block_of(s), p.property, q)) continue;
                std::vector<world::BlockState> its;
                for (u32 v = 0; v < q.values.size(); ++v) its.push_back(world::with_property(s, q.name, v));
                rows.push_back({s, static_cast<i32>(std::strtol(std::string(q.values.front()).c_str(), nullptr, 10)),
                                static_cast<u16>(its.size()), states(its)});
                if (!in.good()) return 0;
            }
            row = {Op::kRandomizedInt, inner, run<ft::IntStates>(in, t_->int_states, rows, "states with a number"),
                   static_cast<u32>(rows.size()), ints_of(in, p.values)};
            break;
        }
        case P::kRuleBased: {
            std::vector<ft::ProviderRule> rules;
            for (usize i = 0; i < p.rules.size() && in.good(); ++i)
                rules.push_back({predicate_of(in, p.rules[i]), provider_of(in, p.terms[i])});
            const u32 fallback = p.terms.size() > p.rules.size() ? provider_of(in, p.terms.back()) + 1u : 0u;
            row = {Op::kRuleBased, run<ft::ProviderRule>(in, t_->provider_rules, rules, "rules"), static_cast<u32>(rules.size()),
                   fallback, 0};
            break;
        }
        case P::kNoise:
        case P::kDualNoise:
        case P::kNoiseThreshold: {
            ft::NoiseProvider n{};
            n.kind = p.kind == P::kNoise       ? ft::NoiseKind::kNoise
                     : p.kind == P::kDualNoise ? ft::NoiseKind::kDualNoise
                                               : ft::NoiseKind::kNoiseThreshold;
            n.noise = layers(*p.noise), n.layers = static_cast<u16>(p.noise->size());
            n.scale = p.scale;
            if (p.kind == P::kNoiseThreshold) {
                n.threshold = p.threshold, n.high_chance = p.high_chance, n.default_state = p.state;
                n.low = states(p.states), n.low_count = few(p.states.size());
                n.high = states(p.high), n.high_count = few(p.high.size());
            } else {
                n.states = states(p.states), n.state_count = few(p.states.size());
            }
            if (p.kind == P::kDualNoise) {
                n.slow = layers(*p.slow), n.slow_layers = static_cast<u16>(p.slow->size());
                n.slow_scale = p.slow_scale, n.variety_min = p.variety[0], n.variety_max = p.variety[1];
            }
            row = {Op::kNoise, add(in, t_->noise_providers, n, "noises"), 0, 0, 0};
            break;
        }
    }
    return add(in, t_->providers, row, "state providers");
}
u16 FeatureRows::provider(Record& in, std::string_view key) {
    std::string name;
    const bool by_name = in.has(key) && Record::is_id(in.look(key).json, name);
    if (by_name)
        if (const auto at = provider_of_name_.find(name); at != provider_of_name_.end()) return at->second;
    StateProvider p;
    if (!read_state_provider(r_, in, key, *why_, p)) return 0;
    const u16 row = provider_of(in, p);
    if (by_name && in.good()) provider_of_name_.emplace(name, row);
    return row;
}

// ---------------------------------------------------------------------------- rule tests

struct FeatureRows::Rule {
    bool is_set = false;
    States states;
    ft::Rule row{};
};

FeatureRows::Rule FeatureRows::rule_made(Record& in, const Record::Both& at) {
    using Op = ft::RuleOp;
    enum Kind { kAllOf, kAlways, kAnyOf, kBlock, kState, kNot, kTag, kHeight, kRandomBlock, kRandomState };
    static constexpr std::string_view kKinds[] = {"minecraft:all_of",
                                                  "minecraft:always_true",
                                                  "minecraft:any_of",
                                                  "minecraft:block_match",
                                                  "minecraft:blockstate_match",
                                                  "minecraft:not",
                                                  "minecraft:tag_match",
                                                  "minecraft:height_match",
                                                  "minecraft:random_block_match",
                                                  "minecraft:random_blockstate_match"};
    Rule out;
    const Within deeper(*this, in);
    if (!in.good() || !r_.files.may().step(kSetBytes / 8)) return out;
    Record its(r_, at.json, at.tag, *why_);
    const std::string type = its.id("predicate_type");
    const auto* const kind = std::ranges::find(kKinds, type);
    if (its.good() && kind == std::end(kKinds)) its.no("Unknown registry key in minecraft:rule_test: " + type);
    if (!its.good()) return in.no(*why_), out;
    const auto of_block = [&] {
        out.states.assign(kSetBytes, 0);
        const u32 b = its.entry("block", "block");
        if (!its.good()) return;
        NamedSet one;
        one.of({static_cast<u16>(b)});
        out.states = states_of(one);
    };
    const auto of_state = [&] {
        out.states.assign(kSetBytes, 0);
        states_add(out.states, state(its, "block_state"));
    };
    const auto drawn = [&] {
        out.row = {Op::kRandomStateIn, set(its, out.states), std::bit_cast<i32>(its.number("probability"))};
    };
    switch (static_cast<Kind>(kind - kKinds)) {
        case kAlways: out.is_set = true, out.states = every_state(); break;
        case kBlock: out.is_set = true, of_block(); break;
        case kState: out.is_set = true, of_state(); break;
        case kTag: {  // TagKey.codec: a name, whether there is such a tag or not
            NamedSet tag;
            tag.registry = "minecraft:block", tag.tag = its.id("tag");
            tag.with(r_.tags(), &r_.files.may());
            out.is_set = true, out.states = states_of(tag);
            break;
        }
        case kRandomBlock: of_block(), drawn(); break;
        case kRandomState: of_state(), drawn(); break;
        case kHeight: out.row = {Op::kHeight, its.whole("min_inclusive"), its.whole("max_inclusive")}; break;
        case kNot: {
            if (!its.has("rule")) its.no("No key rule");
            Rule inner = its.good() ? rule_made(its, {its.json("rule"), its.tag("rule")}) : Rule{};
            if (!its.good()) break;
            if (inner.is_set) {
                out = std::move(inner);
                const States all = every_state();
                for (u32 i = 0; i < kSetBytes; ++i) out.states[i] = static_cast<u8>(~out.states[i] & all[i]);
            } else {
                out.row = {Op::kNot, row_of(its, inner), 0};
            }
            break;
        }
        case kAllOf:
        case kAnyOf: {
            const bool all = kind - kKinds == kAllOf;
            std::vector<Rule> inner;
            for (const Record::Both& one : its.elements("rules")) {
                inner.push_back(rule_made(its, one));
                if (!its.good()) break;
            }
            if (!its.good()) break;
            if (!inner.empty() && std::ranges::all_of(inner, &Rule::is_set)) {
                out = std::move(inner.front());
                for (usize k = 1; k < inner.size(); ++k)
                    for (u32 i = 0; i < kSetBytes; ++i)
                        out.states[i] =
                            static_cast<u8>(all ? out.states[i] & inner[k].states[i] : out.states[i] | inner[k].states[i]);
                break;
            }
            std::vector<u16> rows;
            for (const Rule& r : inner) rows.push_back(row_of(its, r));
            out.row = {all ? Op::kAllOf : Op::kAnyOf, static_cast<i32>(run<u16>(its, t_->rule_lists, rows, "rule tests")),
                       static_cast<i32>(rows.size())};
            break;
        }
    }
    if (!its.good()) in.no(*why_);
    return out;
}
u16 FeatureRows::row_of(Record& in, const Rule& r) {
    return add(in, t_->rules, r.is_set ? ft::Rule{ft::RuleOp::kStateIn, set(in, r.states), 0} : r.row, "rule tests");
}
u16 FeatureRows::rule(Record& in, std::string_view key) {
    if (!in.has(key)) return none(in, "No key " + std::string(key));
    const Rule made = rule_made(in, {in.json(key), in.tag(key)});
    return in.good() ? row_of(in, made) : u16{0};
}

// ---------------------------------------------------------------------------- by name

u32 FeatureRows::named(Named& of, const std::string& id) {
    if (r_.numbers.find(of.folder, id) == Numbers::kNone) return kNone;
    const auto [at, fresh] = of.of.try_emplace(id);
    if (fresh) {
        // One of a pack's: its row is there before its file is read, and places nothing until then.
        const bool placed = &of == placed_.get();
        at->second.row = static_cast<u32>(placed ? t_->placed.size() : t_->features.size());
        if (placed)
            t_->placed.push_back({t_->nothing, 0, 0, true, true}), t_->placed_names.emplace_back(),
                t_->depth_of_placed.push_back(0);
        else
            t_->features.push_back(t_->features[t_->nothing]), t_->depth_of_feature.push_back(0);
    }
    return at->second.row;
}

// Its file is read, if it is not yet.
void FeatureRows::need(Named& of, const std::string& id) {
    const auto at = of.of.find(id);
    if (at == of.of.end() || at->second.is != Named::kUnread) return;
    at->second.is = Named::kReading;
    const usize colon = id.find(':');
    const std::span<const Resources::Resource> stack =
        r_.files.stack(std::string_view(id).substr(0, colon), std::string(of.folder) + "/" + id.substr(colon + 1) + ".json");
    std::string why;
    if (!stack.empty()) {
        Reading::Buffers buffers;
        std::string* const was = std::exchange(why_, &why);
        bool good = r_.read(stack.back(), buffers, why);
        if (good) {
            Record its(r_, buffers.json.root(), buffers.doc.root(), why);
            const u32 row = at->second.row;
            if (&of == placed_.get()) {
                ft::Placed made{};
                u8 deep = 0;
                if (its.good() && placed_row(its, made)) deep = t_->depth_of_feature[made.feature];
                if (its.good()) t_->placed[row] = made, t_->depth_of_placed[row] = deep;
            } else {
                ft::Feature made{};
                const u8 before = std::exchange(t_->deepest, u8{0});
                if (its.good()) feature_row(its, made);
                if (its.good()) t_->features[row] = made, t_->depth_of_feature[row] = t_->deepest;
                t_->deepest = before;
            }
            good = its.good();
        }
        why_ = was;
        if (!good && !r_.files.may().over()) r_.problems.wrong(of.folder, stack.back(), id, why);
    }
    of.of[id].is = Named::kRead;
}

u32 FeatureRows::placed_named(const std::string& id) {
    const u32 row = named(*placed_, id);
    if (row != kNone) need(*placed_, id);
    return row;
}
u32 FeatureRows::feature_named(const std::string& id) {
    const u32 row = named(*features_, id);
    if (row != kNone) need(*features_, id);
    return row;
}

u16 FeatureRows::placed_at(Record& in, const Record::Both& at) {
    const Within deeper(*this, in);
    if (!in.good()) return 0;
    u32 row = 0;
    if (std::string name; Record::is_id(at.json, name)) {
        row = placed_named(name);
        if (row == kNone) {
            in.names_nothing();
            return none(in, "Failed to get element " + name + " from registry minecraft:" + std::string(kPlacedFolder));
        }
        if (placed_->of[name].is == Named::kReading) return none(in, name + " is made of itself");
    } else {
        Record its(r_, at.json, at.tag, *why_);
        row = written_out(its);
        if (its.unbound()) in.names_nothing();
        if (row == kNone) return none(in, *why_);
    }
    if (row > kMostRows) return none(in, "There are more placed features than there is room for");
    const u32 deep = t_->depth_of_placed[row] + 1u;
    if (deep > kDeepest) return none(in, "It is made of more features one within another than this server places");
    t_->deepest = std::max(t_->deepest, static_cast<u8>(deep));
    return static_cast<u16>(row);
}
u32 FeatureRows::written_out(Record& its) {
    ft::Placed made{};
    if (!its.good() || !placed_row(its, made)) return kNone;
    const usize row = t_->placed.size();
    if (row > kMostRows) return its.no("There are more placed features than there is room for"), kNone;
    t_->placed.push_back(made), t_->placed_names.emplace_back();
    t_->depth_of_placed.push_back(t_->depth_of_feature[made.feature]);
    return static_cast<u32>(row);
}

u16 FeatureRows::placed(Record& in, std::string_view key) {
    return in.has(key) ? placed_at(in, {in.json(key), in.tag(key)}) : none(in, "No key " + std::string(key));
}
u16 FeatureRows::feature_at(Record& in, const Record::Both& at) {
    const Within deeper(*this, in);
    if (!in.good()) return 0;
    if (std::string name; Record::is_id(at.json, name)) {
        const u32 row = feature_named(name);
        if (row == kNone) {
            in.names_nothing();
            return none(in, "Failed to get element " + name + " from registry minecraft:" + std::string(kFeatureFolder));
        }
        if (features_->of[name].is == Named::kReading) return none(in, name + " is made of itself");
        if (row > kMostRows) return none(in, "There are more features than there is room for");
        return static_cast<u16>(row);
    }
    Record its(r_, at.json, at.tag, *why_);
    ft::Feature made{};
    const u8 before = std::exchange(t_->deepest, u8{0});
    if (!its.good() || !feature_row(its, made)) {
        t_->deepest = before;
        if (its.unbound()) in.names_nothing();
        return none(in, *why_);
    }
    const u8 deep = std::exchange(t_->deepest, before);
    const u16 row = add(in, t_->features, made, "features");
    if (in.good()) t_->depth_of_feature.push_back(deep);
    return row;
}
u16 FeatureRows::feature(Record& in, std::string_view key) {
    return in.has(key) ? feature_at(in, {in.json(key), in.tag(key)}) : none(in, "No key " + std::string(key));
}

std::vector<u16> FeatureRows::placed_set(Record& in, std::string_view key, bool never_empty) {
    if (!in.has(key)) return in.no("No key " + std::string(key)), std::vector<u16>{};
    return placed_set(in, {in.json(key), in.tag(key)}, never_empty);
}
std::vector<u16> FeatureRows::placed_set(Record& in, const Record::Both& at, bool never_empty) {
    std::vector<u16> out;
    const auto one = [&](const Record::Both& its) {
        out.push_back(placed_at(in, its));
        return in.good();
    };
    if (const std::string_view said = yyjson_is_str(at.json) ? text_of(at.json) : std::string_view(); said.starts_with('#')) {
        proto::Identifier id;
        if (!proto::parse_identifier(said.substr(1), id))
            return in.no("Not a valid resource location: " + std::string(said)), out;
        const std::string name = std::string(id.ns) + ":" + std::string(id.path);
        const proto::Tags::Tag* const tag =
            r_.tags().find("minecraft:" + std::string(kPlacedFolder), name, proto::Tags::Use::kWalked);
        if (!tag) {
            in.names_nothing();
            return in.no("Missing tag: '" + name + "' in 'minecraft:" + std::string(kPlacedFolder) + "'"), out;
        }
        const Numbers::Of& all = r_.numbers.of(kPlacedFolder);
        for (const u32 n : tag->members) {
            const u32 row = placed_named(std::string(all.name(n)));
            if (row == kNone || row > kMostRows) continue;
            out.push_back(static_cast<u16>(row));
            t_->deepest = std::max<u8>(t_->deepest, static_cast<u8>(std::min<u32>(t_->depth_of_placed[row] + 1u, 255)));
        }
        if (t_->deepest > kDeepest) in.no("It is made of more features one within another than this server places");
        return out;
    }
    if (!yyjson_is_arr(at.json)) return one(at), out;
    for (const Record::Both& its : Record::elements_of(at))
        if (!one(its)) return out;
    if (never_empty && out.empty()) in.no("List must have contents");
    return out;
}

// ---------------------------------------------------------------------------- where

bool FeatureRows::placed_row(Record& in, ft::Placed& out) {
    out.feature = feature(in, "feature");
    std::vector<ft::Modifier> made;
    in.each("placement", [&](Record& one) { modifier(one, made.emplace_back()); });
    if (made.size() > 255) in.no("A placed feature of more than 255 placements is not read by this server");
    out.first = static_cast<u16>(run<ft::Modifier>(in, t_->modifiers, made, "placements"));
    out.modifiers = static_cast<u8>(made.size());
    out.ported = out.where = true;
    return in.good();
}

bool FeatureRows::modifier(Record& in, ft::Modifier& out) {
    using Op = ft::ModifierOp;
    // Heightmap.Types, as world::heightmap has them
    static constexpr std::string_view kHeightmaps[] = {"WORLD_SURFACE_WG", "WORLD_SURFACE",   "OCEAN_FLOOR_WG",
                                                       "OCEAN_FLOOR",      "MOTION_BLOCKING", "MOTION_BLOCKING_NO_LEAVES"};
    struct Kind {
        std::string_view name;
        Op op;
    };
    static constexpr Kind kKinds[] = {{"minecraft:block_predicate_filter", Op::kBlockPredicateFilter},
                                      {"minecraft:rarity_filter", Op::kRarityFilter},
                                      {"minecraft:random_chance", Op::kRandomChance},
                                      {"minecraft:surface_relative_threshold_filter", Op::kSurfaceRelativeThresholdFilter},
                                      {"minecraft:surface_water_depth_filter", Op::kSurfaceWaterDepthFilter},
                                      {"minecraft:biome", Op::kBiome},
                                      {"minecraft:count", Op::kCount},
                                      {"minecraft:noise_based_count", Op::kNoiseBasedCount},
                                      {"minecraft:noise_threshold_count", Op::kNoiseThresholdCount},
                                      {"minecraft:count_on_every_layer", Op::kCountOnEveryLayer},
                                      {"minecraft:cuboid", Op::kCuboid},
                                      {"minecraft:environment_scan", Op::kEnvironmentScan},
                                      {"minecraft:heightmap", Op::kHeightmap},
                                      {"minecraft:height_range", Op::kHeightRange},
                                      {"minecraft:in_square", Op::kInSquare},
                                      {"minecraft:offset", Op::kOffset},
                                      {"minecraft:randomly_selected", Op::kRandomlySelected},
                                      {"minecraft:fixed_placement", Op::kFixedPlacement}};
    const Within deeper(*this, in);
    const std::string type = in.id("type");
    const auto* const kind = std::ranges::find(kKinds, type, &Kind::name);
    if (in.good() && kind == std::end(kKinds))
        in.no("Unknown registry key in minecraft:worldgen/placement_modifier_type: " + type);
    if (!in.good()) return false;
    out = {kind->op, 0, 0, 0, 0, 0.0f, 0};
    const auto real = [&](std::string_view key) { return in.real(key); };
    switch (out.op) {
        case Op::kInSquare:
        case Op::kBiome: break;
        case Op::kCount: out.a = ints(in, "count", 0, 4096); break;
        case Op::kCountOnEveryLayer: out.a = ints(in, "count", 0, 256); break;
        case Op::kHeightRange: out.a = heights(in, "height"); break;
        case Op::kHeightmap: out.a = static_cast<i32>(in.one_of("heightmap", kHeightmaps)); break;
        case Op::kRarityFilter: out.a = in.whole("chance", 1); break;
        case Op::kRandomChance: out.f = in.number("chance", 0.0f, 1.0f); break;
        case Op::kBlockPredicateFilter: out.a = predicate(in, "predicate"); break;
        case Op::kOffset: out.a = ints(in, "x", -16, 16), out.b = ints(in, "y", -16, 16), out.c = ints(in, "z", -16, 16); break;
        case Op::kEnvironmentScan: {
            const u32 way = in.one_of("direction_of_search", kDirections);
            if (in.good() && way > world::kUp) in.no("Expected a vertical direction");
            out.flags = way == world::kUp;
            out.a = predicate(in, "target_condition");
            out.b = in.has("allowed_search_condition") ? predicate(in, "allowed_search_condition")
                                                       : predicate_of(in, BlockPredicate{});
            out.d = static_cast<u32>(in.whole("max_steps", 1, 32));
            break;
        }
        case Op::kSurfaceWaterDepthFilter: out.a = in.whole("max_water_depth"); break;
        case Op::kSurfaceRelativeThresholdFilter:
            out.a = static_cast<i32>(in.one_of("heightmap", kHeightmaps));
            out.b = in.whole_or("min_inclusive", INT32_MIN), out.c = in.whole_or("max_inclusive", INT32_MAX);
            break;
        case Op::kNoiseThresholdCount: {
            const double level[] = {real("noise_level")};
            out.a = in.whole("below_noise"), out.b = in.whole("above_noise");
            out.d = run<double>(in, t_->doubles, level, "numbers");
            break;
        }
        case Op::kNoiseBasedCount: {
            const double of[] = {real("noise_factor"), in.has("noise_offset") ? real("noise_offset") : 0.0};
            out.a = in.whole("noise_to_count_ratio");
            out.d = run<double>(in, t_->doubles, of, "numbers");
            break;
        }
        case Op::kCuboid:
            out.a = ints(in, "xz_size", 1, 16), out.b = ints(in, "y_size", 1, 16);
            out.flags = static_cast<u8>(in.flag_or("include_edges", true) | in.flag_or("include_interior", true) << 1);
            break;
        case Op::kFixedPlacement: {
            std::vector<std::array<i32, 3>> all;
            for (const Record::Both& one : in.elements("positions")) {
                std::array<i32, 3> at{};
                if (!place_of(in, one, at.data())) return false;
                // (Beyond any world - Level.isInSpawnableBounds - nothing is placed.)
                if (std::abs(i64{at[1]}) < 20'000'000) all.push_back(at);
            }
            out.a = static_cast<i32>(run<std::array<i32, 3>>(in, t_->positions, all, "positions"));
            out.b = static_cast<i32>(all.size());
            break;
        }
        case Op::kRandomlySelected: {
            std::vector<ft::Modifier> made;
            in.each("placements", [&](Record& one) { modifier(one, made.emplace_back()); });
            if (in.good() && made.empty()) in.no("List must have contents: placements");
            out.a = static_cast<i32>(run<ft::Modifier>(in, t_->modifiers, made, "placements"));
            out.b = static_cast<i32>(made.size());
            break;
        }
    }
    return in.good();
}

bool FeatureRows::place_of(Record& in, const Record::Both& at, i32* out) {
    usize i = 0, n = 0;
    yyjson_val* one = nullptr;
    if (!yyjson_is_arr(at.json) || yyjson_arr_size(at.json) != 3) return in.no("Input is not a list of 3 ints");
    yyjson_arr_foreach(at.json, i, n, one) {
        if (!yyjson_is_num(one)) return in.no("Input is not a list of 3 ints");
        out[i] = Record::int_of(one);
    }
    return true;
}

// ---------------------------------------------------------------------------- the readers

void FeatureRows::read_features() {
    r_.files.each(kFeatureFolder, ".json",
                  [&](const std::string& id, std::span<const Resources::Resource>) { feature_named(id); });
    // Who has which name: those of the jar's that a filter took are nobody's, and no more.
    std::vector<ft::NamedFeature> names;
    std::vector<std::string> own;
    const Numbers::Of& all = r_.numbers.of(kFeatureFolder);
    for (const auto& [id, at] : features_->of)
        if (all.find(id) != Numbers::kNone)
            own.push_back(id);
        else
            t_->features[at.row] =
                t_->features[t_->nothing];  // (a sapling that asks for it by its name finds none, and stays one)
    std::ranges::sort(own);
    const std::span<const std::string> kept = out_.rows.hold(std::move(own));
    for (const std::string& id : kept) names.push_back({id, static_cast<u16>(std::min<u32>(features_->of[id].row, kMostRows))});
    t_->named = std::move(names);
}

void FeatureRows::read_placed() {
    r_.files.each(kPlacedFolder, ".json", [&](const std::string& id, std::span<const Resources::Resource>) { placed_named(id); });
    std::vector<std::string> own;
    std::vector<u32> rows;
    for (const auto& [id, at] : placed_->of)
        if (at.row >= std::size(ft::jar::kPlaced)) own.push_back(id), rows.push_back(at.row);
    const std::span<const std::string> kept = out_.rows.hold(std::move(own));
    for (usize i = 0; i < kept.size(); ++i) t_->placed_names[rows[i]] = kept[i];
}

// What the code of world generation asks by the name of a tag, and no file says: the sets of ft::kTagSets, the heightmaps, what a
// carver leaves be, and by which blocks another stays.
void FeatureRows::go_by_tags() {
    if (!tags_differ(r_)) return;
    // The states of a tag's blocks; of "#x:y", those that hold one of its fluids. (The empty fluid is none, whatever holds it.)
    const auto tagged = [&](std::string_view name) {
        const bool fluids = name.starts_with('#');
        const proto::Tags::Tag* const tag = r_.tags().find(fluids ? "minecraft:fluid" : "minecraft:block", name.substr(fluids));
        std::vector<bool> in(fluids ? proto::gen::tag::fluid::kEntries : proto::gen::tag::block::kEntries);
        if (tag)
            for (const u32 id : tag->members)
                if (id < in.size()) in[id] = true;
        return states_where([&](world::BlockState s) {
            return fluids ? world::fluid_of(s) != 0 && in[world::fluid_type(world::fluid_of(s))] : bool{in[world::block_of(s)]};
        });
    };
    const auto each = [&](States& to, const States& with, auto&& becomes) {
        for (u32 i = 0; i < kSetBytes; ++i) to[i] = static_cast<u8>(becomes(to[i], with[i]));
    };
    const auto set_at = [&](u32 number) {
        const auto at = t_->sets.begin() + static_cast<std::ptrdiff_t>(usize{number} * kSetBytes);
        return States(at, at + kSetBytes);
    };
    for (const ft::TagSet& its : ft::kTagSets) {
        States made = its.always == ~0u ? States(kSetBytes, 0) : set_at(its.always);
        for (const std::string_view with : its.with)
            if (!with.empty()) each(made, tagged(with), [](u32 a, u32 b) { return a | b; });
        if (its.within != ~0u) each(made, set_at(its.within), [](u32 a, u32 b) { return a & b; });
        if (!its.without.empty()) each(made, tagged(its.without), [](u32 a, u32 b) { return a & ~b; });
        std::ranges::copy(made, t_->sets.begin() + static_cast<std::ptrdiff_t>(usize{its.set} * kSetBytes));
    }
    // Heightmap.Types' predicates, and BlockTags.UNCARVABLE.
    const States moves = tagged("minecraft:blocks_motion_in_heightmap"),
                 bare = tagged("minecraft:blocks_motion_in_heightmap_no_leaves"), uncarvable = tagged("minecraft:uncarvable");
    std::vector<u8> heightmaps(world::state::kCount);
    for (u32 s = 0; s < world::state::kCount; ++s) {
        const auto state = static_cast<world::BlockState>(s);
        const bool wet = world::fluid_of(state) != 0;
        heightmaps[s] = static_cast<u8>((world::is_air(state) ? 0 : wg::kWorldSurfaceWg | wg::kWorldSurface) |
                                        (states_has(moves, s) ? wg::kOceanFloorWg | wg::kOceanFloor : 0) |
                                        (wet || states_has(moves, s) ? wg::kMotionBlocking : 0) |
                                        (wet || states_has(bare, s) ? wg::kMotionBlockingNoLeaves : 0) |
                                        (states_has(uncarvable, s) ? wg::kUncarvable : 0));
    }
    out_.rows.set(&wg::kHeightmaps[0], std::span<const u8>(heightmaps));
    // What stands where was asked of the jar's tags ahead (ft::kSurvive): by each block's own rule from here on.
    std::fill_n(t_->survive.begin(), std::size(ft::jar::kSurvive), ft::Survive{ft::SurviveOp::kByRule, 0, 0, 0});
}

void read_placed_features(const Reading& r, Once& out) {
    if (!wanted(r)) return;
    FeatureRows& rows = features_of(r, out);
    rows.go_by_tags(), rows.read_features(), rows.read_placed();
}

}  // namespace server::packs
