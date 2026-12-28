// SPDX-License-Identifier: GPL-3.0-or-later
// BlockTransformer (net.minecraft.core.component, 26.4): what an item makes of the block it is used on, as data packs have it.
// The jar's own four - the axe, the hoe, the honeycomb, the shovel - are rows (world::block_transform) while no pack says
// anything of them. Who carries it out is Game::transform_block (server/items/transformers.cpp).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "server/packs/record.hpp"
#include "server/packs/state_provider.hpp"

namespace server::packs {

struct BlockTransform {  // BlockTransformer.BlockTransformData
    StateProvider provider;
    Record::Sound sound;   // none, where it is not said
    u32 level_event = 0;   // TransformParticle.levelEvent; 0: none
    u8 disallowed = 0;     // disallowedFaces, a bit a Direction
    std::string loot;      // "": it gives nothing besides
    bool at_face = false;  // DropStrategy.CLICKED_FACE
    bool from_neighbors = true, copper_chest = false, consume = true;
    i32 item_damage = 0;
};
struct BlockTransformers {
    using One = std::vector<BlockTransform>;
    std::vector<std::shared_ptr<const One>> all;  // by their numbers; null: there is none to be had, and it transforms nothing
};
std::shared_ptr<const BlockTransformers> with_tags(std::shared_ptr<const BlockTransformers> of, const proto::Tags& tags,
                                                   Allowance* may);

}  // namespace server::packs
