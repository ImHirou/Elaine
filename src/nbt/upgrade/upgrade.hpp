// SPDX-License-Identifier: GPL-3.0-or-later
// Tags that an older version of the game wrote, made what this one writes: what vanilla's DataFixerUpper does with a structure
// template as it is read (TemplateSource.readStructure: DataFixTypes.STRUCTURE.updateToCurrentVersion).
// docs/conventions/old-versions.md.
//
// It is a chain of steps, each named after the data fix of the jar it is a port of (net.minecraft.util.datafix.fixes) and run for
// a tag that is older than the fix, from 1.14 (1948) to now. A library over nbt::Tree with no ties to the rest of the server: no
// state, no clock, no files, so any thread may call it.
//
// A file is a stranger's. What a step does not find as its version has it is left as it is; nothing here fails.
#pragma once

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
// appended: it is of this version or of a newer one, and is read as it is.
bool structure(Tag root, i32 from, base::ByteBuf& out, Said& said);

// ...and the parts it is made of, each by itself. A tag may be gone when it comes back (no tag: a bed has no block entity any
// more).
void block_state(Tree& state, i32 from, Said& said);    // {Name, Properties} -> {id, properties}
void block_entity(Tree& entity, i32 from, Said& said);  // with its id
void item(Tree& stack, i32 from, Said& said);
void entity(Tree& entity, i32 from, Said& said);  // with its id, and who sits on it

}  // namespace nbt::upgrade
