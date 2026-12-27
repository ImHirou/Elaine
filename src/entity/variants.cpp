// SPDX-License-Identifier: GPL-3.0-or-later
#include "base/live.hpp"
#include "entity/variant_choice.hpp"

namespace entity {

LIVE_TABLE constinit const VariantChoice* variant_choice[kVariantRegistries] = {};

}  // namespace entity
