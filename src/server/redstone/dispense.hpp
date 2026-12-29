// SPDX-License-Identifier: GPL-3.0-or-later
// What dispensers do, as rows (gen::dispense: the jar's lists, or a data pack's), and what a stack says for itself made into one.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "item/dispense_behavior.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/float_provider.hpp"

#include PROTO_GEN_DISPENSE_HPP

namespace server {

// One that a stack lists. (Its sound, which may be one written out, is not in it: item::DispenseBehavior::sound.)
proto::gen::dispense::Behavior dispense_row(const item::DispenseBehavior& its);

// FloatProvider.sample
float dispense_drawn(const proto::gen::dispense::Drawn& number, const packs::Draws& draws);

// What a ProjectileItem flies as, by its item; null: it is none ("dispensed.getItem() instanceof ProjectileItem").
const proto::gen::dispense::ShotAs* shot_as(u32 item);

// The first ShootProjectileDispenseBehavior among what a dispenser would do with the stack, or DEFAULT
// (OminousItemSpawner.spawnProjectile).
struct ShotBy {
    proto::gen::dispense::Behavior row;
    std::vector<item::DispenseBehavior> own;  // what `written` lies in
    item::Sound written;                      // a sound the stack has said; none: the row's
};
void shot_by(const item::ItemStack& stack, ShotBy& out);

}  // namespace server
