// SPDX-License-Identifier: GPL-3.0-or-later
// What an enchantment does, out of its file: for the reader of the rest of it (read/enchantments.cpp).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "server/packs/enchantment_effects.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

struct Once;

// So many kinds of particles rise from what one explosion blows away: they are in the packet that everybody near is sent. (The
// jar's have two.)
inline constexpr usize kMostClouds = 64;

// `effects` of the enchantment `its`: null where it has none, or where the record is no good any more. The functions that it
// runs go into `functions`, each once. `own`: it is the jar's file.
std::shared_ptr<const EnchantmentDoes> read_enchantment_effects(const Reading& r, Record& its, bool own, Once& out,
                                                                std::vector<std::string>& functions, std::string& why);

// `location_based_effects` of the sulfur cube's archetype `its` (EnchantmentEffectComponents.validatedListCodec, of what
// ENCHANTED_LOCATION has), as the `location_changed` of an enchantment: likewise.
std::shared_ptr<const EnchantmentDoes> read_location_effects(const Reading& r, Record& its, bool own, Once& out,
                                                             std::vector<std::string>& functions, std::string& why);

}  // namespace server::packs
