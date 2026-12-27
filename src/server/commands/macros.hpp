// SPDX-License-Identifier: GPL-3.0-or-later
// The lines of a function that are filled in when it is called: StringTemplate and what MacroFunction makes of its arguments -
// "$say $(what)", called with {what:"hello"}. Text alone; who reads the lines is server/commands/kept_lines.hpp.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"

namespace server::macros {

inline constexpr u32 kMostLine = 2'000'000;  // CommandFunction.checkCommandLineLength, in UTF-16 units

// A line with what stands between its variables, and which of the function's parameters each of those is.
struct Template {
    std::vector<std::string> segments;
    std::vector<u32> variables;
    std::vector<u32> units;  // of each segment, its length in UTF-16 units
};
// StringTemplate.fromString, of a line without its '$'. A variable that is new is one more of `parameters` (FunctionBuilder.
// getArgumentIndex). False: no variable, one that does not end, or one of a name that none can have.
bool read(std::string_view line, std::vector<std::string>& parameters, Template& out);

// StringTemplate.substitute. Nought - or how long the line had become, in UTF-16 units, when that was more than one may have:
// `out` is what there was of it by then.
u32 fill(const Template& line, const std::vector<std::string>& values, std::string& out);
// CommandFunction.checkCommandLineLength, of one that had become so long: what it throws.
std::string too_long(u32 units, std::string_view line);

// MacroFunction.stringify: what a variable is filled in with. A text is itself, without quotes; a number has no letter behind it,
// and a fraction fifteen digits at the most (base::java_decimal); anything else is as it is written in SNBT.
std::string text_of(nbt::Tag tag);

// List.hashCode of the parameters: MacroFunction names what it has filled in by it ("minecraft:foo/-1234").
i32 hash_of(const std::vector<std::string>& parameters);

}  // namespace server::macros
