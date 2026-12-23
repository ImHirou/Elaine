// SPDX-License-Identifier: GPL-3.0-or-later
// What a class below TamableAnimal says of itself, where TamableAnimal asks it (server/mobs/tame.cpp;
// docs/conventions/taming.md).
//
// A class - a wolf, a cat, a parrot, a nautilus - is one TameClass in Game::tame_class's table (tame.cpp), by the type; its
// functions are the game's, in the class's own file. What a class does not say is null (or false), and is as TamableAnimal,
// Animal and Mob have it.
#pragma once

#include "server/game.hpp"

namespace server {

struct Game::TameClass {
    u32 type;
    // canFlyToOwner: it is put beside its owner on leaves too.
    bool flies = false;
    // applyTamingSideEffects, and a setTame of its own ("super.setTame(..); reassessTameGoals()"): behind the flag, which says by
    // now what it is. `side_effects`: it became so in the world, or is read of a tag that names no owner - else (a tag that names
    // one) only what goes by the flag is done, for the tag has said the rest. It is run too for one that was so already.
    void (Game::*tamed)(u32 row, bool side_effects) = nullptr;
    // wantsToAttack(target, owner). (canAttack - not its owner - is asked before it: TargetGoal.canAttack.)
    bool (Game::*wants)(u32 row, u32 target, u32 owner) const = nullptr;
    // canMate(partner), beside Animal's (another one, of its class, both in love).
    bool (Game::*mates)(u32 row, u32 partner) const = nullptr;
    // usePlayerItem, where it is its own: true - it has taken what it takes out of the hand. False: Mob's is run.
    bool (Game::*uses)(u32 row, u32 pi, u32 hand) = nullptr;
    // playEatingSound, where that is not the eating sound of its sound variant.
    void (Game::*eats)(u32 row) = nullptr;
};

}  // namespace server
