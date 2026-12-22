// SPDX-License-Identifier: GPL-3.0-or-later
// Who comes on whom, as far as it is arithmetic (server/mobs/jockeys.cpp; docs/conventions/riding.md, "Who comes on whom").
#pragma once

#include "base/types.hpp"

namespace server::jockeys {

// The section an entity is in: the block it stands in, sixteen to a side (EntitySection).
struct Section {
    i32 x, y, z;
};

// Level.getEntitiesOfClass goes through the sections a box touches in this order: "for (x = minX; x <= maxX; ++x)" over
// "sectionIds.subSet(SectionPos.asLong(x, 0, 0), SectionPos.asLong(x, -1, -1) + 1)" (EntitySectionStorage.
// forEachAccessibleNonEmptySection) - by x, and of one x by z and then y as the bits of a SectionPos have them: what is below
// nought comes behind what is not. Which of two is looked into first; of one section, neither.
constexpr bool before(Section a, Section b) {
    if (a.x != b.x) return a.x < b.x;
    const u32 az = static_cast<u32>(a.z) & 0x3FFFFF, bz = static_cast<u32>(b.z) & 0x3FFFFF;
    if (az != bz) return az < bz;
    return (static_cast<u32>(a.y) & 0xFFFFF) < (static_cast<u32>(b.y) & 0xFFFFF);
}

}  // namespace server::jockeys
