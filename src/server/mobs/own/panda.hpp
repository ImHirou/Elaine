// SPDX-License-Identifier: GPL-3.0-or-later
// What a panda keeps behind its mind (docs/conventions/mob-ai.md, "A class's hooks"), and its genes: the code that uses it is
// server/mobs/mob_panda.cpp. What it shows - its counters, its genes, what it is at - is the entity's (Store::shown).
#pragma once

#include <string_view>

#include "server/mobs/goals.hpp"

namespace server {

struct PandaOwn {
    double roll[2];     // rollDelta, x and z: what its roll began with
    u64 told_at;        // PandaLookAtPlayerGoal.setTarget: whom its breeding goal has it look at (an entity handle; 0: nobody) -
    bool told_to_look;  // - since that goal last looked
    bool got_bamboo;    // gotBamboo: it was given some while it was after somebody
    bool did_bite;      // didBite: it bit whom it was after, and is no aggressive one
    i32 roll_counter;   // rollCounter
};
MOBS_OWN(Panda, PandaOwn)

namespace panda {

enum Flag : u32 { kSneezes = 2, kRolls = 4, kSits = 8, kLies = 16 };  // DATA_ID_FLAGS (FLAG_*)

// Panda.Gene, by its id, and the names a tag has them by.
enum Gene : u32 { kNormal, kLazy, kWorried, kPlayful, kBrown, kWeak, kAggressive, kGenes };
constexpr std::string_view kGeneNames[kGenes] = {"normal", "lazy", "worried", "playful", "brown", "weak", "aggressive"};
constexpr bool recessive(u32 gene) { return gene == kBrown || gene == kWeak; }

// Gene.getVariantFromGenes: what it is like - by its main gene, but one that is recessive only where the hidden one is the same.
constexpr u32 variant_of(u32 main, u32 hidden) { return recessive(main) && main != hidden ? kNormal : main; }

// Gene.getRandom, of "random.nextInt(16)".
constexpr u32 gene_of(u32 drawn) {
    if (drawn == 0) return kLazy;
    if (drawn == 1) return kWorried;
    if (drawn == 2) return kPlayful;
    if (drawn == 4) return kAggressive;
    if (drawn < 9) return kWeak;
    return drawn < 11 ? kBrown : kNormal;
}

struct Genes {
    u32 main = kNormal, hidden = kNormal;
};
// setGeneFromParents: one of the two of each parent (getOneOfGenesRandomly) - whose is the main one is drawn first -, and then
// each one time in thirty-two another altogether. `draw(n)`: nextInt(n); nextBoolean is draw(2) != 0.
template <class Draw>
Genes child_of(const Genes& a, const Genes& b, Draw&& draw) {
    const auto one_of = [&](const Genes& of) { return draw(2) != 0 ? of.main : of.hidden; };
    const bool first = draw(2) != 0;
    Genes young;
    young.main = one_of(first ? a : b);
    young.hidden = one_of(first ? b : a);
    if (draw(32) == 0) young.main = gene_of(draw(16));
    if (draw(32) == 0) young.hidden = gene_of(draw(16));
    return young;
}

}  // namespace panda

}  // namespace server
