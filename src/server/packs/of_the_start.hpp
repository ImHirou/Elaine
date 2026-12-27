// SPDX-License-Identifier: GPL-3.0-or-later
// What packs say that is read once and that no table has a row for - because it is a tree -, as it was read when the server
// started: what merchants sell, what a mob's equipment is enchanted by, what an item makes of a block. Null: no pack says
// anything of that kind, and the program's rows hold.
//
// **What these name by a tag is of the last `/reload`** (in vanilla a HolderSet.Named is bound anew). So what a game goes by is a
// part of its Library, made of this and of the tags (follow_tags): the same object, where no tag that is named holds anything
// else.
#pragma once

#include <memory>

namespace proto {
class Tags;
}

namespace server {
namespace trades {
struct Stock;  // server/items/trade_stock.hpp
}
namespace packs {

struct BlockTransformers;     // server/packs/block_transformer.hpp
struct EnchantmentEffects;    // server/packs/enchantment_effects.hpp
struct EnchantmentProviders;  // server/packs/enchantment_provider.hpp
struct Library;
class Allowance;

struct OfTheStart {
    std::shared_ptr<const trades::Stock> trades;
    std::shared_ptr<const EnchantmentProviders> providers;
    std::shared_ptr<const BlockTransformers> transformers;
    // What enchantments do, all there are, where a pack says anything of one.
    std::shared_ptr<const EnchantmentEffects> effects;
};
const OfTheStart& of_the_start();
void set_of_the_start(OfTheStart its);  // before there is another thread

// Library::trades, providers and transformers of `out`, with these tags (null: the jar's), behind `last` (null: there is none
// before it). Where no pack says anything of a kind but one of the tags that the jar's name holds something else, that is all of
// the jar's, read out of its files. (Library::effects not: what the jar's enchantments do are rows, and what a tag says of those
// is patched where they lie.) What they come to hold is counted by `may` (null: by nobody); where that is too much it says so
// (Allowance::over), and `out` is none to be used.
void follow_tags(const proto::Tags* tags, const Library* last, Library& out, Allowance* may);

}  // namespace packs
}  // namespace server
