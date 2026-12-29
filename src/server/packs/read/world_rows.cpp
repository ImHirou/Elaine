// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/world_rows.hpp"

#include <algorithm>
#include <bit>
#include <utility>

#include "server/packs/json.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"
#include "world/gen_chunk.hpp"

namespace server::packs {

namespace {

// (A rule within a rule, a height in a list of heights, a processor over a processor.)
constexpr u32 kDeepest = 16;

constexpr std::string_view kHeightmaps[] = {"WORLD_SURFACE_WG", "WORLD_SURFACE",   "OCEAN_FLOOR_WG",
                                            "OCEAN_FLOOR",      "MOTION_BLOCKING", "MOTION_BLOCKING_NO_LEAVES"};
static_assert(std::size(kHeightmaps) == world::heightmap::kCount);
constexpr std::string_view kAxes[] = {"x", "y", "z"};

std::string_view plain(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : std::string_view(); }

template <class T>
std::vector<T> of_the_program(const base::Rows<T>& rows) {
    return {rows.begin(), rows.end()};
}

WorldRows::States no_state() { return WorldRows::States(ft::kStateSetBytes); }
WorldRows::States every_state() {
    WorldRows::States all(ft::kStateSetBytes);
    for (u32 s = 0; s < world::state::kCount; ++s) all[s >> 3] |= static_cast<u8>(1u << (s & 7));
    return all;
}

}  // namespace

template <class T>
u16 WorldRows::append(Record& in, std::vector<T>& to, std::span<const T> rows) {
    return append_rows(in, r_.files.may(), to, rows, [this](const T& a, const T& b) {
        if constexpr (std::is_same_v<T, ft::Processor>)
            return same(a, b);
        else
            return says(a) == says(b);
    });
}

bool WorldRows::same(const ft::Processor& a, const ft::Processor& b) const {
    if (a.op != b.op || a.value != b.value || a.set != b.set || a.number != b.number || a.rule_count != b.rule_count)
        return false;
    if (a.op == ft::ProcessorOp::kCapped) return a.rules == b.rules || same(processors_[a.rules], processors_[b.rules]);
    for (u32 i = 0; i < a.rule_count; ++i)
        if (says(processor_rules_[a.rules + i]) != says(processor_rules_[b.rules + i])) return false;
    return true;
}
bool WorldRows::same(ft::ProcessorList a, ft::ProcessorList b) const {
    if (a.count != b.count) return false;
    for (u32 i = 0; i < a.count; ++i)
        if (!same(processors_[a.first + i], processors_[b.first + i])) return false;
    return true;
}

WorldRows::WorldRows(const Reading& r, Once& out)
    : r_(r),
      out_(out),
      sets_(of_the_program(ft::kStateSets)),
      ints_(of_the_program(ft::kInts)),
      int_entries_(of_the_program(ft::kIntEntries)),
      height_entries_(of_the_program(ft::kHeightEntries)),
      heights_(of_the_program(ft::kHeights)),
      rules_(of_the_program(ft::kRules)),
      rule_lists_(of_the_program(ft::kRuleLists)),
      position_tests_(of_the_program(ft::kPositionTests)),
      processors_(of_the_program(ft::kProcessors)),
      processor_rules_(of_the_program(ft::kProcessorRules)),
      loot_tables_(of_the_program(ft::kLootTables)) {
    std::vector<bool> by_tags(
        ft::kStateSetCount);  // (those the code asks by a tag's name, and no file's: FeatureRows::go_by_tags)
    for (const ft::TagSet& its : ft::kTagSets) by_tags[its.set] = true;
    for (usize at = 0; at < sets_.size(); at += ft::kStateSetBytes)
        if (!by_tags[at / ft::kStateSetBytes])
            set_of_.try_emplace(States(sets_.begin() + static_cast<std::ptrdiff_t>(at),
                                       sets_.begin() + static_cast<std::ptrdiff_t>(at + ft::kStateSetBytes)),
                                static_cast<u16>(at / ft::kStateSetBytes));
}

WorldRows& world_rows_of(const Reading& r, Once& out) {
    if (!out.world) out.world = std::make_shared<WorldRows>(r, out);
    return *out.world;
}

void WorldRows::done() {
    out_.rows.take(ft::kStateSets, std::move(sets_));
    out_.rows.take(ft::kInts, std::move(ints_));
    out_.rows.take(ft::kIntEntries, std::move(int_entries_));
    out_.rows.take(ft::kHeights, std::move(heights_));
    out_.rows.take(ft::kHeightEntries, std::move(height_entries_));
    out_.rows.take(ft::kRules, std::move(rules_));
    out_.rows.take(ft::kRuleLists, std::move(rule_lists_));
    out_.rows.take(ft::kPositionTests, std::move(position_tests_));
    out_.rows.take(ft::kProcessors, std::move(processors_));
    out_.rows.take(ft::kProcessorRules, std::move(processor_rules_));
    out_.rows.take(ft::kLootTables, std::move(loot_tables_));
}

// ---------------------------------------------------------------------------- block states

void WorldRows::add_block(States& to, u32 block) {
    const u32 first = world::block_info(block).first_state;
    const u32 end = block + 1 < world::state::kBlockCount ? world::block_info(block + 1).first_state : world::state::kCount;
    for (u32 s = first; s < end; ++s) to[s >> 3] |= static_cast<u8>(1u << (s & 7));
}

WorldRows::States WorldRows::blocks(Record& in, std::string_view key) {
    States of = no_state();
    for (const u32 block : in.entries(key, "block"))
        if (block < world::state::kBlockCount) add_block(of, block);
    return of;
}

u16 WorldRows::set(Record& in, const States& states) {
    const auto [at, is_new] = set_of_.try_emplace(states, static_cast<u16>(sets_.size() / ft::kStateSetBytes));
    if (!is_new) return at->second;
    if (sets_.size() / ft::kStateSetBytes >= 0xFFFF || !r_.files.may().keep(usize{ft::kStateSetBytes} * 2)) {
        in.no("there are more sets of blocks than there may be of all packs");
        set_of_.erase(at);
        return 0;
    }
    sets_.insert(sets_.end(), states.begin(), states.end());
    return at->second;
}

bool WorldRows::state(Record& in, Record::Both at, std::string_view what, u16& out) {
    if (!at.json) return in.no("No key " + std::string(what));
    world::BlockState made = 0;
    if (!block_state_of(at.tag, made)) return in.no("No block state in " + std::string(what) + ": it names no block there is");
    out = static_cast<u16>(made);
    return true;
}

// ---------------------------------------------------------------------------- numbers and heights

u16 WorldRows::number(Record& in, const IntProvider& of) {
    // Where a number would be drawn below what an int counts vanilla ends in an exception as it draws. Here that is said now.
    if (!of.drawable())
        return in.no(
                   "No number can be drawn of it: its ends are further apart than an int counts, or its plateau lies outside of "
                   "them"),
               0;
    ft::Int row{};
    switch (of.kind) {
        case IntProvider::kConstant: row = {ft::IntOp::kConstant, of.min, 0, 0, 0, 0}; break;
        case IntProvider::kUniform: row = {ft::IntOp::kUniform, of.min, of.max, 0, 0, 0}; break;
        case IntProvider::kBiasedToBottom: row = {ft::IntOp::kBiasedToBottom, of.min, of.max, 0, 0, 0}; break;
        case IntProvider::kVeryBiasedToBottom: row = {ft::IntOp::kVeryBiasedToBottom, of.min, of.max, 0, 0, 0}; break;
        case IntProvider::kTrapezoid: row = {ft::IntOp::kTrapezoid, of.min, of.max, of.plateau, 0, 0}; break;
        case IntProvider::kClampedNormal: row = {ft::IntOp::kClampedNormal, of.min, of.max, 0, of.mean, of.deviation}; break;
        case IntProvider::kClamped: row = {ft::IntOp::kClamped, of.min, of.max, number(in, of.terms[0]), 0, 0}; break;
        case IntProvider::kWeightedList: {
            std::vector<ft::Entry> entries;
            for (usize i = 0; i < of.terms.size(); ++i)
                entries.push_back({number(in, of.terms[i]), of.weights[i] - (i ? of.weights[i - 1] : 0)});
            row = {ft::IntOp::kWeightedList,
                   append(in, int_entries_, std::span<const ft::Entry>(entries)),
                   static_cast<i32>(entries.size()),
                   of.weights.back(),
                   0,
                   0};
            break;
        }
    }
    return append(in, ints_, row);
}

u16 WorldRows::number(Record& in, std::string_view key, std::string& why, i32 least, i32 most) {
    IntProvider made;
    if (!read_int_provider(r_, in, key, why, made)) return in.no(why), 0;
    // IntProviders.validateCodec
    if (const i32 low = made.least(), high = made.most(); low < least || high > most) {
        in.no("Value provider " + (low < least ? "too low: " + std::to_string(least) : "too high: " + std::to_string(most)) +
              " [" + std::to_string(low) + "-" + std::to_string(high) + "] (" + std::string(key) + ")");
        return 0;
    }
    return number(in, made);
}

// VerticalAnchor.CODEC: one of four, and no more than one. `what`: the field it is.
bool WorldRows::anchor(Record& in, Record::Both at, std::string_view what, i32& by, ft::Anchor& from) {
    static constexpr std::string_view kWays[] = {"absolute", "above_bottom", "below_top", "relative_to_sea_level"};
    static_assert(static_cast<u32>(ft::Anchor::kSeaLevel) == 3);
    constexpr i32 kLowest = -2032, kHighest = 2031;  // DimensionType.MIN_Y, MAX_Y
    const std::string of_it = what.empty() ? std::string() : " (" + std::string(what) + ")";
    if (!Record::is_record(at.json)) return in.no("No height: it is none of an anchor's four forms" + of_it);
    u32 ways = 0;
    in.record_of(at, [&](Record& its) {
        for (u32 way = 0; way < std::size(kWays); ++way) {
            if (!its.has(kWays[way])) continue;
            ++ways;
            by = its.whole(kWays[way], kLowest, kHighest), from = static_cast<ft::Anchor>(way);
        }
        if (ways != 1)
            its.no((ways == 0 ? "No height: it is none of an anchor's four forms" : "Both alternatives read successfully") +
                   of_it);
    });
    return in.good();
}

// HeightProvider.CONSTANT_OR_DISPATCH_CODEC: an anchor, or {type: ...}.
ft::Height WorldRows::height(Record& in, Record::Both at, u32 deep) {
    ft::Height row{ft::HeightOp::kConstant, 0, 0, 0};
    if (deep > kDeepest) return in.no("It is nested deeper than this server reads"), row;
    if (!Record::is_record(at.json)) return in.no("No height"), row;
    bool typed = false;
    in.record_of(at, [&](Record& its) { typed = its.has("type"); });
    if (!typed) {
        anchor(in, at, "", row.min, row.min_anchor);
        return row;
    }
    in.record_of(at, [&](Record& its) {
        const std::string type = its.id("type");
        const std::string_view kind = plain(type);
        const auto range = [&](ft::HeightOp op) {
            row.op = op;
            anchor(its, its.look("min_inclusive"), "min_inclusive", row.min, row.min_anchor);
            if (its.good()) anchor(its, its.look("max_inclusive"), "max_inclusive", row.max, row.max_anchor);
        };
        if (kind == "constant") {
            anchor(its, its.look("value"), "value", row.min, row.min_anchor);
        } else if (kind == "uniform") {
            range(ft::HeightOp::kUniform);
        } else if (kind == "biased_to_bottom" || kind == "very_biased_to_bottom") {
            range(kind == "biased_to_bottom" ? ft::HeightOp::kBiasedToBottom : ft::HeightOp::kVeryBiasedToBottom);
            row.inner = its.whole_or("inner", 1, 1);
        } else if (kind == "trapezoid") {
            range(ft::HeightOp::kTrapezoid);
            row.inner = its.whole_or("plateau", 0);
        } else if (kind == "weighted_list") {
            std::vector<ft::Entry> entries;
            i32 total = 0;
            const std::vector<i32> weights = read_weighted(its, "distribution", [&](Record& one, Record::Both data) {
                const ft::Height of = height(one, data, deep + 1);
                if (one.good()) entries.push_back({keep(one, of), 0});
            });
            if (!its.good()) return;
            for (usize i = 0; i < entries.size(); ++i) entries[i].weight = weights[i], total += weights[i];
            row = {ft::HeightOp::kWeightedList, append(its, height_entries_, std::span<const ft::Entry>(entries)),
                   static_cast<i32>(entries.size()), total};
        } else {
            its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:height_provider_type]: " + type);
        }
    });
    return row;
}

u16 WorldRows::keep(Record& in, const ft::Height& height) { return append(in, heights_, height); }

// ---------------------------------------------------------------------------- rule tests

WorldRows::Tested WorldRows::tested(Record& its, u32 deep) {
    Tested made;
    if (deep > kDeepest) return its.no("It is nested deeper than this server reads"), made;
    const std::string type = its.id("predicate_type");
    const std::string_view kind = plain(type);
    const auto one_state = [&](u16 state) {
        made.states = no_state();
        made.states[state >> 3] |= static_cast<u8>(1u << (state & 7));
    };
    const auto one_block = [&] {
        made.states = no_state();
        if (const u32 block = its.entry("block", "block"); its.good()) add_block(made.states, block);
    };
    const auto drawn = [&] {
        const float chance = its.number("probability");
        made.row = {ft::RuleOp::kRandomStateIn, set(its, made.states), std::bit_cast<i32>(chance)};
        made.in = false;
    };
    u16 state = 0;
    if (kind == "always_true") {
        made.states = every_state();
    } else if (kind == "block_match") {
        one_block();
    } else if (kind == "random_block_match") {
        one_block();
        if (its.good()) drawn();
    } else if (kind == "blockstate_match" || kind == "random_blockstate_match") {
        if (!this->state(its, "block_state", state)) return made;
        one_state(state);
        if (kind == "random_blockstate_match") drawn();
    } else if (kind == "tag_match") {
        // TagKey.codec: the name of a tag there may be none of.
        made.states = no_state();
        const std::string tag = its.id("tag");
        if (const proto::Tags::Tag* const of = its.good() ? r_.tags().find("minecraft:block", tag) : nullptr)
            for (const u16 block : of->members) add_block(made.states, block);
    } else if (kind == "height_match") {
        made.in = false;
        const i32 least = its.whole("min_inclusive"), most = its.whole("max_inclusive");
        made.row = {ft::RuleOp::kHeight, least, most};
    } else if (kind == "not") {
        its.within("rule", [&](Record& inner) { made = tested(inner, deep + 1); });
        if (!its.good()) return made;
        if (made.in) {
            const States every = every_state();
            for (usize i = 0; i < made.states.size(); ++i) made.states[i] = static_cast<u8>(every[i] & ~made.states[i]);
        } else {
            made.row = {ft::RuleOp::kNot, row_of(its, made), 0};
        }
    } else if (kind == "all_of" || kind == "any_of") {
        const bool all = kind == "all_of";
        std::vector<Tested> of;
        its.each("rules", [&](Record& inner) { of.push_back(tested(inner, deep + 1)); });
        if (!its.good()) return made;
        if (std::ranges::all_of(of, &Tested::in)) {  // (of none: all of them hold, and not any)
            made.states = all ? every_state() : no_state();
            for (const Tested& one : of)
                for (usize i = 0; i < made.states.size(); ++i)
                    made.states[i] = static_cast<u8>(all ? made.states[i] & one.states[i] : made.states[i] | one.states[i]);
            return made;
        }
        std::vector<u16> rows;
        for (const Tested& one : of) rows.push_back(row_of(its, one));
        made.in = false;
        made.row = {all ? ft::RuleOp::kAllOf : ft::RuleOp::kAnyOf, append(its, rule_lists_, std::span<const u16>(rows)),
                    static_cast<i32>(rows.size())};
    } else {
        its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:rule_test_type]: " + type);
    }
    return made;
}

u16 WorldRows::row_of(Record& in, const Tested& test) {
    return append(in, rules_, test.in ? ft::Rule{ft::RuleOp::kStateIn, set(in, test.states), 0} : test.row);
}

std::array<i32, 2> WorldRows::ends(u32 row) const {
    const ft::Int& its = ints_[row];
    switch (its.op) {
        case ft::IntOp::kConstant: return {its.a, its.a};
        case ft::IntOp::kClamped: {
            const auto [least, most] = ends(static_cast<u32>(its.c));
            return {std::max(its.a, least), std::min(its.b, most)};
        }
        case ft::IntOp::kWeightedList: {
            std::array<i32, 2> all{INT32_MAX, INT32_MIN};
            for (i32 i = its.a; i < its.a + its.b; ++i) {
                const auto [least, most] = ends(int_entries_[static_cast<usize>(i)].value);
                all = {std::min(all[0], least), std::max(all[1], most)};
            }
            return all;
        }
        default: return {its.a, its.b};
    }
}

u16 WorldRows::rule(Record& in, std::string_view key) {
    u16 row = 0;
    in.within(key, [&](Record& its) {
        const Tested made = tested(its, 0);
        if (its.good()) row = row_of(its, made);
    });
    return row;
}

// ---------------------------------------------------------------------------- processors

u16 WorldRows::loot_table(Record& in, const std::string& id) {
    for (usize i = 1; i < loot_tables_.size(); ++i)
        if (loot_tables_[i] == id) return static_cast<u16>(i);
    if (loot_tables_.size() >= 0xFFFF || !r_.files.may().keep(id.size() + sizeof(std::string_view)))
        return in.no("there are more loot tables than there may be of all packs"), 0;
    const std::span<const char> name = out_.rows.hold(std::vector<char>(id.begin(), id.end()));
    loot_tables_.push_back({name.data(), name.size()});
    return static_cast<u16>(loot_tables_.size() - 1);
}

// ProcessorRule.CODEC
void WorldRows::rules(Record& in, std::vector<ft::ProcessorRule>& out) {
    in.each("rules", [&](Record& its) {
        ft::ProcessorRule row{};
        row.input = rule(its, "input_predicate");
        row.location = rule(its, "location_predicate");
        state(its, "output_state", row.output_state);
        // PosRuleTest. (lenientOptionalFieldOf: one that is wrong is as if it were not there.)
        if (its.has("position_predicate") && Record::is_record(its.json("position_predicate"))) {
            std::string unheard;
            bool there = false;
            ft::PositionTest test{};
            Record where(r_, its.json("position_predicate"), its.tag("position_predicate"), unheard);
            const std::string type = where.id("predicate_type");
            const std::string_view kind = plain(type);
            if (kind == "linear_pos" || kind == "axis_aligned_linear_pos") {
                test.min_chance = where.number_or("min_chance", 0.0f), test.max_chance = where.number_or("max_chance", 0.0f);
                test.min_dist = where.whole_or("min_dist", 0), test.max_dist = where.whole_or("max_dist", 0);
                test.axis = kind == "linear_pos" ? u8{3} : static_cast<u8>(where.one_of_or("axis", kAxes, 1));
                there = where.good();
                // (Its constructor throws, and that is no codec's error: the file is none.)
                if (there && test.min_dist >= test.max_dist)
                    its.no("Invalid range: [" + std::to_string(test.min_dist) + "," + std::to_string(test.max_dist) + "]");
            }
            if (there && its.good()) {
                row.position = static_cast<u16>(1 + append(its, position_tests_, test));
            }
        }
        its.within_if_there("block_entity_modifier", [&](Record& gives) {
            const std::string type = gives.id("type");
            const std::string_view kind = plain(type);
            if (kind == "append_loot") {
                const std::string table = gives.id("loot_table");
                if (gives.good()) row.loot_table = loot_table(gives, table);
            } else if (kind == "clear") {
                row.gives = ft::Gives::kNothing;
            } else if (kind == "append_static") {
                const nbt::Tag data = gives.tag("data");
                if (data.type != nbt::kCompound) return gives.no("Not a compound tag: data"), void();
                // (What a block entity says of itself is not a rule's to say: BlockEntity.loadWithComponents does not read it.)
                base::ByteBuf entries;
                nbt::Writer w(entries);
                for (const nbt::Tag e : data.entries())
                    if (const std::string_view name = e.name(); name != "id" && name != "x" && name != "y" && name != "z")
                        w.put_raw(name, e.type, e.bytes());
                if (!r_.files.may().keep(entries.len))
                    return gives.no("what the rules of all packs put into blocks is more than there may be"), void();
                const std::span<const char> kept = out_.rows.hold(std::vector<char>(entries.data, entries.data + entries.len));
                row.gives = ft::Gives::kData, row.data = {kept.data(), kept.size()};
            } else if (kind != "passthrough") {
                gives.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:rule_block_entity_modifier]: " + type);
            }
        });
        if (its.good()) out.push_back(row);
    });
}

// StructureProcessorType.SINGLE_CODEC. `any`: false where it does nothing (NopProcessor).
bool WorldRows::processor(Record& its, ft::Processor& out, bool& any, u32 deep) {
    if (deep > kDeepest) return its.no("It is nested deeper than this server reads");
    const std::string type = its.id("processor_type");
    const std::string_view kind = plain(type);
    any = true;
    if (kind == "block_ignore") {
        States of = no_state();
        for (const Record::Both& one : its.elements("blocks")) {  // (WEIRD_BLOCK_STATE_CODEC: a state, for its block)
            u16 state = 0;
            if (!this->state(its, one, "blocks", state)) return false;
            add_block(of, world::block_of(state));
        }
        if (its.good()) out = {ft::ProcessorOp::kBlockIgnore, 0.0f, set(its, of), 0, 0};
    } else if (kind == "block_age") {
        out = {ft::ProcessorOp::kBlockAge, its.number("mossiness"), 0, 0, 0};
    } else if (kind == "block_rot") {
        const float integrity = its.number("integrity", 0.0f, 1.0f);
        u32 of = 0;
        if (its.has("rottable_blocks")) {
            const States states = blocks(its, "rottable_blocks");
            if (its.good()) of = 1u + set(its, states);
        }
        out = {ft::ProcessorOp::kBlockRot, integrity, static_cast<u16>(of), 0, 0};
    } else if (kind == "protected_blocks") {
        const States states = blocks(its, "value");
        if (its.good()) out = {ft::ProcessorOp::kProtectedBlocks, 0.0f, set(its, states), 0, 0};
    } else if (kind == "rule") {
        std::vector<ft::ProcessorRule> rows;
        rules(its, rows);
        if (its.good())
            out = {ft::ProcessorOp::kRule, 0.0f, 0, append(its, processor_rules_, std::span<const ft::ProcessorRule>(rows)),
                   static_cast<u16>(rows.size())};
    } else if (kind == "capped") {
        ft::Processor of{};
        bool does = false;
        its.within("delegate", [&](Record& inner) { processor(inner, of, does, deep + 1); });
        std::string why;
        const u16 limit = number(its, "limit", why, 1);  // IntProviders.POSITIVE_CODEC
        if (!its.good()) return false;
        // (One over what does nothing, or over another one - which does its work only where it stands by itself -, changes
        // nothing: but the whole template is gone through for it, and nothing is seen of that.)
        if (!does || of.op == ft::ProcessorOp::kCapped) return any = false, true;
        const ft::Int& most = ints_[limit];
        const bool constant = most.op == ft::IntOp::kConstant;
        out = {ft::ProcessorOp::kCapped,     0.0f, constant ? u16{0} : static_cast<u16>(limit + 1u),
               append(its, processors_, of), 1,    constant ? most.a : 0};
    } else if (kind == "gravity") {
        const u32 map = its.one_of_or("heightmap", kHeightmaps, world::heightmap::kWorldSurfaceWg);
        out = {ft::ProcessorOp::kGravity, 0.0f, static_cast<u16>(map), 0, 0, its.whole_or("offset", 0)};
    } else if (kind == "jigsaw_replacement") {
        out = {ft::ProcessorOp::kJigsawReplacement, 0.0f, 0, 0, 0};
    } else if (kind == "lava_submerged_block") {
        out = {ft::ProcessorOp::kLavaSubmerged, 0.0f, 0, 0, 0};
    } else if (kind == "blackstone_replace") {
        out = {ft::ProcessorOp::kBlackstoneReplace, 0.0f, 0, 0, 0};
    } else if (kind == "nop") {
        any = false;
    } else {
        its.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:structure_processor]: " + type);
    }
    return its.good();
}

ft::ProcessorList WorldRows::list(Record& in, std::span<const Record::Both> all, u32 deep) {
    std::vector<ft::Processor> rows;
    for (const Record::Both& one : all) {
        ft::Processor row{};
        bool any = false;
        in.record_of(one, [&](Record& its) { processor(its, row, any, deep); });
        if (!in.good()) return {};
        if (any) rows.push_back(row);
    }
    return {append(in, processors_, std::span<const ft::Processor>(rows)), static_cast<u16>(rows.size())};
}

ft::ProcessorList WorldRows::processors(Record& in, std::string_view key) {
    const Record::Both at = in.look(key);
    if (!at.json) return in.no("No key " + std::string(key)), ft::ProcessorList{};
    if (Record::is_list(at.json)) return list(in, in.elements(key), 0);  // (Codec.withAlternative: the processors alone)
    ft::ProcessorList made{};
    read_processor_lists();
    const u32 number =
        in.holder(key, "worldgen/processor_list", [&](Record& its) { made = list(its, its.elements("processors"), 0); });
    if (number == Numbers::kNone || !in.good()) return made;
    if (number >= lists_.size() || !lists_[number].good) return in.no("a list of processors that is none is named"), made;
    return lists_[number].rows;
}

void WorldRows::read_processor_lists() {
    if (std::exchange(lists_read_, true)) return;
    const Numbers::Of& numbers = r_.numbers.of("worldgen/processor_list");
    lists_.resize(numbers.count());
    r_.each("worldgen/processor_list", [&](const Element& e, std::string& why) {
        const u32 number = numbers.find(e.id);
        Named made;
        // DIRECT_CODEC: {processors: [...]}, or the list alone - which is no record.
        const bool alone = Record::is_list(e.json);
        Record in = alone ? Record(r_, why) : Record(r_, e, why);
        made.rows = list(in, alone ? Record::parts({e.json, e.tag}) : in.elements("processors"), 0);
        made.good = in.good();
        if (made.good && number < lists_.size()) lists_[number] = std::move(made);
        return in.good();
    });
}

}  // namespace server::packs
