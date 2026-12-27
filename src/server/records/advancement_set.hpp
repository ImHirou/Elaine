// SPDX-License-Identifier: GPL-3.0-or-later
// The advancements of a world whose packs touch them: a part of the packs' Library (docs/conventions/data-packs.md), the jar's
// and the packs' together, made whole by its reader (server/packs/read/advancements.cpp) and never written again.
//
// Its rows are those of the program's own tables (tools/mcgen/gen_advancements.py, gen_criteria.py), numbered by the same rule,
// and `tables` says where they lie: who asks for an advancement asks advancement::tables(), and does not know whose they are.
// What the jar's have none of stands beside them: titles that are more than a key, rewards of loot and of a function, conditions
// that no row can say (criteria::Beside).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "server/items/loot_table.hpp"
#include "server/records/advancements.hpp"
#include "server/records/asks.hpp"

namespace server::packs {

struct Advancements : std::enable_shared_from_this<Advancements> {
    Advancements() = default;
    Advancements(const Advancements&) = delete;
    Advancements& operator=(const Advancements&) = delete;

    advancement::Tables tables;  // over what follows

    // ---- the rows (gen_advancements.py says what each is)
    std::vector<advancement::gen::Row> rows;  // (`gives`: a place in `gifts`)
    std::vector<u8> bytes;
    std::vector<unsigned long long> requirements;
    std::vector<u32> lists;
    std::vector<u16> members, tree, by_id, advancement_of, name_of;
    std::vector<advancement::gen::Tree> roots;
    std::vector<u8> trigger_of;
    std::vector<std::string> distinct;    // the names of criteria, sorted
    std::vector<std::string_view> names;  // ...over them

    // DisplayInfo.title and description, as tags in the wire form: of the first so many (Tables::shown).
    struct Shown {
        std::vector<u8> title, description;
    };
    std::vector<Shown> displays;

    // AdvancementRewards, but for the experience.
    struct Gift {
        std::vector<LootTable> loot;       // each by its name, or written out
        std::vector<std::string> recipes;  // by their ids, whether there is one or not
        std::string function;              // "": none
    };
    std::vector<Gift> gifts;

    // ---- what a criterion asks
    criteria::Made asks;

    // ---- what a player's file knows a criterion by: if there is one of both its names among the jar's, the jar's number for it;
    // else its names (Advancements::save).
    std::vector<u16> jar_of;  // by criterion: the jar's; kNone
    std::vector<u16> of_jar;  // by the jar's: the criterion; kNone

    // What it was read out of, whole files, and what those name that has to be there: a reading that comes to the same hands this
    // one on (Reading::last). `names_conditions`: they name a predicate or a number as well, which are not listed here - then it
    // is read again.
    u64 print[2] = {0, 0};
    std::vector<std::string> tables_named, recipes_named;
    bool names_conditions = false;
};

}  // namespace server::packs
