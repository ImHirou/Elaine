// SPDX-License-Identifier: GPL-3.0-or-later
// Rows of world generation out of packs' files (docs/conventions/world-generation.md, "What can grow"): what more than one kind
// of `worldgen/` is made of - sets of block states, rule tests, numbers and heights that are drawn, lists of processors. Each
// begins as the program's own and is appended to; what is there already is found again, so the same file makes the same rows.
//
// One reading's (world_rows_of), whoever asks first: structures and features. Behind the last reader read_kinds calls `done`,
// which puts the longer tables in the place of the program's.
#pragma once

#include <algorithm>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

#include "server/packs/int_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace server::packs {

namespace ft = proto::gen::worldgen::feature;

// What a row says, for the question whether another one says the same. (One that leads to a list says what stands in that, and
// not where it lies: who has such rows compares the lists.)
inline auto says(const ft::Int& r) { return std::tie(r.op, r.a, r.b, r.c, r.fa, r.fb); }
inline auto says(const ft::Entry& r) { return std::tie(r.value, r.weight); }
inline auto says(const ft::Height& r) { return std::tie(r.op, r.min, r.max, r.inner, r.min_anchor, r.max_anchor); }
inline auto says(const ft::Rule& r) { return std::tie(r.op, r.a, r.b); }
inline auto says(const ft::PositionTest& r) { return std::tie(r.min_chance, r.max_chance, r.min_dist, r.max_dist, r.axis); }
inline auto says(const ft::ProcessorRule& r) {
    return std::tie(r.input, r.location, r.output_state, r.loot_table, r.position, r.gives, r.data);
}
inline auto says(const u16& r) { return std::tie(r); }

// These rows behind those there are - or, where the same stand there already, one after the other, no more than where that is:
// the first of them. 16 bits say which.
// `same`: whether two say the same (by `says`, which each file has for the rows it makes).
template <class T, class Same>
u16 append_rows(Record& in, Allowance& may, std::vector<T>& to, std::span<const std::type_identity_t<T>> rows, const Same& same) {
    if (rows.empty()) return 0;
    const auto at = std::search(to.begin(), to.end(), rows.begin(), rows.end(), same);
    if (at != to.end()) return static_cast<u16>(at - to.begin());
    if (to.size() + rows.size() > 0xFFFF || !may.step(to.size() / 4 + 1) || !may.keep(rows.size_bytes())) {
        in.no("there is more of it than there may be of all packs");
        return 0;
    }
    to.insert(to.end(), rows.begin(), rows.end());
    return static_cast<u16>(to.size() - rows.size());
}

class WorldRows {
  public:
    // A set of block states, a bit each, as ft::kStateSets has them.
    using States = std::vector<u8>;

    WorldRows(const Reading& r, Once& out);
    void done();

    // What a file needs that nobody here has yet - "the feature x:hay, which this server does not read" -: whatever is made of it
    // is not to be had, though nothing is wrong with it. What was said last; empty: nothing. (structures.cpp says it in the log.)
    std::string lacks;

    // RegistryCodecs.holderSet(Registries.BLOCK), of a field: the blocks, by all their states.
    States blocks(Record& in, std::string_view key);
    static void add_block(States& to, u32 block);
    u16 set(Record& in, const States& states);  // its number
    // ...and the bytes of the one of that number, for who makes one of the program's anew.
    std::span<u8> set_at(u32 number) { return {&sets_[usize{number} * ft::kStateSetBytes], ft::kStateSetBytes}; }

    // BlockState.CODEC: a block's name, which is its default state, or {id, properties}.
    bool state(Record& in, std::string_view key, u16& out) { return state(in, in.look(key), key, out); }
    bool state(Record& in, Record::Both at, std::string_view what, u16& out);

    // IntProviders.CODEC: a row of ft::kInts. `least`: what it may come to at the lowest (IntProviders.validateCodec).
    u16 number(Record& in, std::string_view key, std::string& why, i32 least = INT32_MIN, i32 most = INT32_MAX);
    u16 number(Record& in, const IntProvider& of);  // ...of one that has been read
    // HeightProvider.CODEC: what a row of ft::kHeights says of it. `keep`: such a row, for whom that is more than he can say
    // himself.
    ft::Height height(Record& in, Record::Both at, u32 deep = 0);
    u16 keep(Record& in, const ft::Height& height);

    // RuleTest.CODEC: a row of ft::kRules.
    u16 rule(Record& in, std::string_view key);

    // StructureProcessorType.LIST_CODEC: a list by its name in the registry, one written out, or its processors alone.
    ft::ProcessorList processors(Record& in, std::string_view key);
    // Whether two lists do the same, wherever each lies.
    bool same(ft::ProcessorList a, ft::ProcessorList b) const;
    // The lists of the registry, by their numbers. (Read when somebody first names one, or by their own reader; once.)
    void read_processor_lists();

  private:
    struct Tested {  // a RuleTest: a set of states - and so what is made of such alone is one -, or a row
        bool in = true;
        States states;
        ft::Rule row{};
    };
    Tested tested(Record& in, u32 deep);
    u16 row_of(Record& in, const Tested& test);
    template <class T>
    u16 append(Record& in, std::vector<T>& to, std::span<const T> rows);
    template <class T>
    u16 append(Record& in, std::vector<T>& to, const T& row) {
        return append(in, to, std::span<const T>(&row, 1));
    }
    bool same(const ft::Processor& a, const ft::Processor& b) const;
    bool anchor(Record& in, Record::Both at, std::string_view what, i32& by, ft::Anchor& from);
    ft::ProcessorList list(Record& in, std::span<const Record::Both> all, u32 deep);
    bool processor(Record& in, ft::Processor& out, bool& any, u32 deep);
    void rules(Record& in, std::vector<ft::ProcessorRule>& out);
    u16 loot_table(Record& in, const std::string& id);

    const Reading& r_;
    Once& out_;
    std::string why_;
    std::vector<u8> sets_;
    std::map<std::vector<u8>, u16> set_of_;
    std::vector<ft::Int> ints_;
    std::vector<ft::Entry> int_entries_, height_entries_;
    std::vector<ft::Height> heights_;
    std::vector<ft::Rule> rules_;
    std::vector<u16> rule_lists_;
    std::vector<ft::PositionTest> position_tests_;
    std::vector<ft::Processor> processors_;
    std::vector<ft::ProcessorRule> processor_rules_;
    std::vector<std::string_view> loot_tables_;
    struct Named {
        ft::ProcessorList rows{};
        std::string lacks;
        bool good = false;
    };
    std::vector<Named> lists_;  // by the registry's numbers
    bool lists_read_ = false;
};

// Those of this reading, made when they are first asked for.
WorldRows& world_rows_of(const Reading& r, Once& out);

}  // namespace server::packs
