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
#include <string>
#include <vector>

#include "base/rows.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/files.hpp"

#include PROTO_GEN_LOOT_HPP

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
class WrittenSounds;  // server/packs/read/sounds.hpp

// A set of items, or of enchantments, that the rows of enchantments name by its place (loot::kItemSets), and that is what a tag
// of a pack's holds. (One of the jar's that they name is no such set: loot::kTagSet.)
struct SetOfTag {
    u32 set;
    std::string registry, tag;  // in full
};

struct OfTheStart {
    std::shared_ptr<const trades::Stock> trades;
    std::shared_ptr<const EnchantmentProviders> providers;
    std::shared_ptr<const BlockTransformers> transformers;
    std::shared_ptr<const proto::Tags> tags;  // those it began with; null: the jar's
    std::vector<SetOfTag> sets;
    // loot::kItemSets and kSetItems as the start has left them: what a reload changes of `sets` lies on those.
    base::Rows<proto::gen::loot::ItemSet> item_sets{nullptr, 0};
    base::Rows<unsigned short> set_items{nullptr, 0};
    // The files of the kinds that are read into rows and name tags, where the packs had a say in the kind as the server started -
    // the one that counted of each name, a pack's or the jar's -: they are read again when the tags hold something else
    // (followed.hpp).
    PackFiles::Texts files;
    std::shared_ptr<WrittenSounds> sounds;  // the numbers of the sounds that are written out in them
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
