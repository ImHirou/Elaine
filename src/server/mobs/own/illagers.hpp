// SPDX-License-Identifier: GPL-3.0-or-later
// What an illager that casts spells keeps behind its mind (server/mobs/spells.hpp, mob_evoker.cpp, mob_illusioner.cpp). Which
// spell that is, is shown and so the entity's (gen::shown: spellcaster_illager::kSpellCasting).
#pragma once

namespace server {

struct SpellcasterOwn {  // SpellcasterIllager
    i32 casts_for;       // spellCastingTickCount (`SpellTicks`): the ticks of its mind it casts for yet
};
MOBS_OWN(SpellcasterIllager, SpellcasterOwn)

struct EvokerOwn {  // Evoker
    u64 sheep;      // wololoTarget: the sheep it is about to make red (a handle); 0: none
};
MOBS_OWN(Evoker, EvokerOwn)

}  // namespace server
