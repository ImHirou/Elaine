// SPDX-License-Identifier: GPL-3.0-or-later
// The structure templates that world generation names, as rows (proto::gen::worldgen::tpl::kTemplates): one table for all who
// name one - an element of a pool, a feature, a fossil -, behind the jar's, and the words that a start compares (kNames). Once
// has it while packs are read, and puts it in place when every reader is through.
//
// Of the jar's own rows those lead to a slot whose name a pack has a file of: whoever has their numbers written down - an igloo,
// a mansion - places the pack's as well. And ahead of the packs comes what lies in the world's own `generated/`
// (StructureTemplateManager's sources), as it is when the server starts.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/live.hpp"
#include "server/packs/once.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/record.hpp"
#include "server/packs/world_templates.hpp"

namespace server::packs {

namespace tpl = proto::gen::worldgen::tpl;

class TemplateRows {
  public:
    // `files`: null where no pack is on. `world`: the world's directory, "" for one that is not kept.
    TemplateRows(const Resources* files, std::string world);

    // The row of a template by its name, which is an identifier in full. There is one for a name that nobody has a file of as
    // well (StructureTemplateManager.getOrCreate): of nothing.
    u16 row(Record& in, const std::string& id);
    // A word of the tables, to be compared or looked up: one is made of what is none.
    u16 word(Record& in, const std::string& text);

    const tpl::Template& at(u16 row) const { return rows_[row]; }
    std::string_view text(u16 word) const { return names_[word]; }
    u32 words() const { return static_cast<u32>(names_.size()); }
    // The pools that the jigsaws of a template name, whoever's it is.
    const std::vector<std::string>& pools_in(u16 row);

    // Everything into its place - and which pool each word is the name of -, and into the word that a world keeps what the files
    // are. (Behind the reader of the pools.)
    void put(Once& out);

  private:
    // Where the file of that name lies, if there is one that is not the jar's; whether nobody has one.
    void find(tpl::Template& row, const std::string& id, bool of_the_jars);
    std::string_view keep(std::string_view text);
    u16 new_word(std::string_view text);

    const Resources* files_;
    std::string world_;  // "": there is no `generated/` to look into
    std::vector<tpl::Template> rows_;
    std::vector<std::string_view> names_;
    std::unordered_map<std::string_view, u16> row_of_, word_of_;
    base::LiveRows kept_;  // their letters
    std::vector<TemplateFile> slots_;
    std::vector<std::vector<std::string>> named_;  // of each slot: pools_in
    std::unordered_map<u16, std::vector<std::string>> named_by_the_jars_;
    bool changed_ = false;  // of the jar's rows and words there is more, or another
};

TemplateRows& template_rows_of(const Reading& r, Once& out);

}  // namespace server::packs
