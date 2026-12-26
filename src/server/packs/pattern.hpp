// SPDX-License-Identifier: GPL-3.0-or-later
// A regular expression as java.util.regex.Pattern reads one: what a pack's `filter` names files by (IdentifierPattern), and what
// allowed_symlinks.txt may say of a link's target.
//
// (Not std::regex: that throws for a mistake, which ends this server, and may take the stack with a long text.)
//
// Read: everything a pattern over names is written with - groups, alternatives, classes with their unions and intersections, the
// quantifiers (greedy, lazy and possessive), anchors, \b, looking ahead and behind, atomic groups, the flags i and s, \Q...\E.
// Not read, and refused by name: what refers back to a group (\1, \k<name>), \G, \p{...} but for the ASCII classes.
//
// The text is bytes: what the names of a pack are made of is ASCII.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/allowance.hpp"

namespace server::packs {

class Pattern {
  public:
    // False, with what is wrong with it: PatternSyntaxException.
    static bool compile(std::string_view source, Allowance& may, Pattern& out, std::string& why);

    // What it takes is taken of `may`: a text may cost two million tries, and where that has run out nothing is found any more.
    bool find(std::string_view text, Allowance& may) const;     // Matcher.find: somewhere in the text (Pattern.asPredicate)
    bool matches(std::string_view text, Allowance& may) const;  // Matcher.matches: the whole of it

  private:
    struct Compiler;
    struct Run;
    struct Step {
        enum Op : u8 {
            kSet,     // one byte of sets_[a]
            kSplit,   // on at a, and if that comes to nothing at b (both from here)
            kJump,    // on at a
            kBegin,   // ^ \A
            kEnd,     // $ \Z: the end, or ahead of the line's end that is the last of the text
            kVery,    // \z
            kWord,    // \b; a: \B
            kMark,    // where round `a` of a loop began
            kMoved,   // ...and that it has come on since
            kAtomic,  // what stands here up to its kDone, once; on at a
            kAhead,   // ...that it could stand here; b: that it could not
            kBehind,  // ...that it ends here; b: that it does not
            kDone,
        } op;
        i32 a = 0, b = 0;
    };
    using Set = std::array<u64, 4>;

    std::vector<Step> steps_;
    std::vector<Set> sets_;
    u32 marks_ = 0;
};

}  // namespace server::packs
