// SPDX-License-Identifier: GPL-3.0-or-later
// Tags that an older version of the game wrote, made what this one writes: what vanilla's DataFixerUpper does with a structure
// template as it is read (TemplateSource.readStructure: DataFixTypes.STRUCTURE.updateToCurrentVersion).
// docs/conventions/old-versions.md.
//
// It is a chain of steps, each named after the data fix of the jar it is a port of (net.minecraft.util.datafix.fixes) and run for
// a tag that is older than the fix, from 1.14 (1948) to now. A library over nbt::Tree with no ties to the rest of the server: no
// state, no clock, no files, so any thread may call it.
//
// A file is a stranger's. What a step does not find as its version has it is left as it is.
//
// What it costs: a tag is walked once a step that is for something in it, and once more for each of those that ran, to see what
// is there now; so a file costs its tags times the steps that touch them, twice. There is an end to that (Work, schema.hpp), at
// ten times what the most costly template of a hundred packs takes; a file beyond it is given up, and that is said.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "nbt/tree.hpp"

namespace nbt::upgrade {

inline constexpr i32 kOldest = 1948;  // the first fix that is here; what is older is brought up from here on, as far as that goes
inline constexpr i32 kNoVersion = 500;  // NbtUtils.getDataVersion(tag, 500): of a template that does not say
extern const i32 kNow;                  // SharedConstants.WORLD_VERSION

// What was not understood, for whoever reads a pack to say once (docs/conventions/old-versions.md, "What is said").
class Said {
  public:
    enum class Kind : u8 {
        kTooOld,       // a template from before kOldest
        kEntity,       // an entity's id that its version does not have: the entity is left as it is
        kBlockEntity,  // ...a block entity's
        kText,         // a text that is no JSON: it is kept as the plain string it is
        kEffect,       // an effect's number that names none
        kTooMuch,      // a template or a tag that would cost more than a file may: it was given up
    };
    struct Line {
        Kind kind;
        std::string what;
        u32 times;
    };
    void add(Kind kind, std::string_view what);
    const std::vector<Line>& lines() const { return lines_; }

  private:
    static constexpr usize kMostLines = 64, kMostName = 100;  // (a file may hold a million names)
    std::vector<Line> lines_;
};
std::string_view name_of(Said::Kind kind);  // "entity", ...: for a line of a log

// The version a template says it is of.
i32 version_of(Tag structure);

// A structure template, whole: its entities, the tags of its blocks and its palettes are brought up from `from`; all else, and
// every block without a tag, is copied as it lies. Appends a tag in the network form (Form::kNameless). False, and nothing
// appended: it is of this version or of a newer one, or was given up, and is read as it is.
//
// What is appended may be deeper than Doc::parse takes (512): a text is one string until 1.21.5 and has a depth of its own as a
// tag. Who parses it asks whether that went well, and has a template that cannot be read if it did not.
bool structure(Tag root, i32 from, base::ByteBuf& out, Said& said);

// ...and the parts it is made of, each by itself. A tag may be gone when it comes back (no tag: a bed has no block entity any
// more). False: it was given up, and what is left of it is neither what it was nor what it should be.
bool block_state(Tree& state, i32 from, Said& said);    // {Name, Properties} -> {id, properties}
bool block_entity(Tree& entity, i32 from, Said& said);  // with its id
bool item(Tree& stack, i32 from, Said& said);
bool entity(Tree& entity, i32 from, Said& said);  // with its id, and who sits on it

// One of these as it lies in a file of ours (Form::kNameless), which has it by itself: a mob's tag in a chunk, a chest's.
// Appended to `out` as it is now. False, and nothing appended: it is what it was - for most there is nothing to do -, or is no
// such tag. `id`: what it is, where the file says that beside it and not in it; what comes out does not say it either.
enum class What : u8 { kEntity, kBlockEntity, kText };
bool in_bytes(What what, std::string_view id, std::span<const u8> tag, i32 from, base::ByteBuf& out);

}  // namespace nbt::upgrade
