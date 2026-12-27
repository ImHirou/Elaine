// SPDX-License-Identifier: GPL-3.0-or-later
// A data pack's functions as they stand in their files (CommandFunction.fromLines, StringTemplate), and the tags of them.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/library.hpp"
#include "server/packs/tags.hpp"

namespace server::packs {

inline constexpr u32 kMostLine = 2'000'000;  // of one line, in UTF-16 units: CommandFunction.checkCommandLineLength

// Whether a line is a command: Commands.validateParseResults. False, with `why` as the source of it would be told.
struct LineCheck {
    bool (*good)(void* ctx, std::string_view line, std::string& why) = nullptr;
    void* ctx = nullptr;
};

// The lines of a file, without its comments and what is blank, and what a backslash at a line's end continues made one. Each is
// held against `check`; one that begins with a '$' - a macro's, which keeps that - against StringTemplate's rules. False, with
// `why` in vanilla's words: the function is not there.
bool read_function(std::string_view bytes, const LineCheck& check, Allowance& may, Function& out, std::string& why);

// StringTemplate.fromString of a macro's line, without its '$': "say $(what)". False, with `why`.
bool good_template(std::string_view line, std::string& why);

// The tags of the functions in `made` (tags.hpp: resolve_tags).
void build_tags(const TagFiles& files, Functions& made, std::span<const std::string> packs, Allowance& may,
                std::vector<std::string>& log);

}  // namespace server::packs
