// SPDX-License-Identifier: GPL-3.0-or-later
// What a portal does to who is in it - docs/conventions/dimensions.md, step 6: "Entities cross".
//
//   Entity.setAsInsidePortal, handlePortal, PortalProcessor   ->  set_inside_portal(), ...
//
// The blocks themselves - what a portal is made of, how one is lit and how it breaks - are
// server/portal_blocks.cpp; their entityInside ends here.
#include "server/game.hpp"

namespace server {

// Entity.setAsInsidePortal(portal, pos): the entity in `row` had its box in a block of a portal of `kind` at
// `pos` this tick. (What the entity itself must be to use one - Entity.canUsePortal - is asked here, not by
// the block.)
void Game::set_inside_portal(u32 row, PortalKind kind, proto::BlockPos pos) {
    (void)row, (void)kind, (void)pos;  // (step 6: being built)
}

}  // namespace server
