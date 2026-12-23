// SPDX-License-Identifier: GPL-3.0-or-later
// How far a player is with every advancement: PlayerAdvancements (docs/conventions/records.md, "Advancements").
//
// An advancement and a criterion are named by their numbers (tools/mcgen/advancement_data.py): the advancements a client can be
// shown come first, and an advancement's criteria are a range of the criteria's numbers.
//
//   award         Game::award_criterion: one criterion is met (PlayerAdvancements.award) - what is rewarded and announced follows
//   what listens  a criterion that is not met, of an advancement that is not done (registerListeners): `listening`. Per trigger
//                 there is one bit for all of its (Player::listens), which whatever happens is asked for first.
#pragma once

#include <span>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include PROTO_GEN_TRIGGERS_HPP

namespace server {

namespace trigger = proto::gen::triggers;  // trigger::kInventoryChanged

class Advancements {
  public:
    bool listening(u32 criterion) const;  // activeTriggers has it
    bool done(u32 advancement) const;     // AdvancementProgress.isDone

    // ---- as the player's file keeps it (PlayerData::advancements): bytes that begin with a version of their own; none: a new
    // player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);
};

}  // namespace server
