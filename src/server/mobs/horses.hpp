// SPDX-License-Identifier: GPL-3.0-or-later
// A horse and its kin - horse, donkey, mule, skeleton horse, zombie horse, llama, trader llama (AbstractHorse) -: what a tag says
// of one that is nobody else's to read (addAdditionalSaveData). What it shows is in its Cold (its flags, its coat, its chest),
// what its class keeps beside its goals behind its mind (HorseOwn, server/mobs/goals.hpp), what it carries its Hold.
// server/mobs/mob_horse.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

struct HorseTag {
    HoldTag hold;
};

}  // namespace server
