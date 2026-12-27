// SPDX-License-Identifier: GPL-3.0-or-later
// RuleTest.test (net.minecraft.world.level.levelgen.structure.templatesystem, 26.3): what a block state at a height is to whoever
// would replace it - an ore, a structure's processor -, drawn from whichever source that one has. Every kind of it, one within
// another as far as somebody has written them: a `not` over one that draws draws as well. Long lists of them are paid for
// (Region::pay).
#pragma once

#include <bit>

#include "worldgen/feature.hpp"

namespace worldgen {

template <class Random>
bool rule_holds(Region& region, const ft::Rule& rule, u32 state, i32 y, Random& random) {
    switch (rule.op) {
        case ft::RuleOp::kStateIn: return in_state_set(static_cast<u32>(rule.a), state);
        case ft::RuleOp::kHeight: return rule.a <= y && y <= rule.b;
        case ft::RuleOp::kNot: return !rule_holds(region, ft::kRules[rule.a], state, y, random);
        case ft::RuleOp::kAllOf:
            if (!region.pay(rule.b)) return false;
            for (i32 i = rule.a; i < rule.a + rule.b; ++i)
                if (!rule_holds(region, ft::kRules[ft::kRuleLists[i]], state, y, random)) return false;
            return true;
        case ft::RuleOp::kAnyOf:
            if (!region.pay(rule.b)) return false;
            for (i32 i = rule.a; i < rule.a + rule.b; ++i)
                if (rule_holds(region, ft::kRules[ft::kRuleLists[i]], state, y, random)) return true;
            return false;
        case ft::RuleOp::kRandomStateIn:  // RandomBlockMatchTest, RandomBlockStateMatchTest: a draw only where the block is it
            return in_state_set(static_cast<u32>(rule.a), state) && random.next_float() < std::bit_cast<float>(rule.b);
    }
    return false;
}

}  // namespace worldgen
