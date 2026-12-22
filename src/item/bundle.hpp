// SPDX-License-Identifier: GPL-3.0-or-later
// What a bundle holds: net.minecraft.world.item.component.BundleContents and its Mutable (26.3).
//
// A bundle takes one stack's worth of things: each weighs the part of a full stack it is, as an exact fraction
// (org.apache.commons.lang3.math.Fraction), and all of them together one at the most. A bundle in a bundle weighs what it
// holds and a sixteenth, a hive with bees in it all there is.
//
// The contents are a component of the stack (BUNDLE_CONTENTS) and are stored as every other: bytes, which nothing changes in
// place. So what is done to a bundle is: open() it, put in or take out, and write() the stack that holds the outcome.
// Which of them the wheel has picked is no part of the component's value - vanilla's BundleContents has it beside the list,
// and neither its codecs nor its equals() know of it - and goes with the stack (ItemStack::bundle_pick).
//
// Where this differs from vanilla, knowingly:
//   * what does not fit a patch - a mebibyte (kMaxPatchBytes), or more bundles in one another than are read
//     (kMaxPatchDepth) - does not go in, as if it were too heavy;
//   * one that holds more than kMostStacksRead stacks is shut - a creative client writes a quarter of a million into a mebibyte,
//     and every click would read them all: nothing goes in, as in vanilla, for it is too heavy, and nothing comes out;
//   * where the sum of the weights is no fraction of two ints (stacks of sizes a command gave them), vanilla's insertion
//     throws, and what was on its way is lost; here it does not go in.
#pragma once

#include <span>
#include <vector>

#include "base/types.hpp"
#include "item/stack.hpp"

namespace item {

// org.apache.commons.lang3.math.Fraction, as far as a bundle needs it. Not `ok`: it would have thrown (ArithmeticException) -
// and so would whatever is made of it.
struct Fraction {
    i32 n = 0, d = 1;
    bool ok = true;

    static constexpr Fraction none() { return {0, 1, false}; }
    Fraction plus(Fraction o) const;   // add
    Fraction minus(Fraction o) const;  // subtract
    Fraction times(Fraction o) const;  // multiplyBy
    Fraction over(Fraction o) const;   // divideBy
    bool operator==(const Fraction&) const = default;
};

// So many stacks are read of what one holds, those that lie in them among them, however deep. (One that was filled by hand has a
// hundred and fifteen at the most: each weighs a ninety-ninth at the least, and a bundle a sixteenth. A crossbow in it has
// three.)
inline constexpr u32 kMostStacksRead = 1024;

// BundleContents.getWeight, of one of them. Not `ok`: the weight of what a bundle in it holds is none.
Fraction bundle_weight(const ItemStack& s);

class Bundle {
  public:
    // "self.get(DataComponents.BUNDLE_CONTENTS)", asMutable(). False: the stack has no such component.
    // (Contents whose weight is no fraction are none from here on - "return new Mutable()" - as in vanilla.)
    bool open(const ItemStack& bundle);

    // It holds more than is read (kMostStacksRead): to all below it is full, and has nothing to give.
    bool shut() const { return shut_; }

    // How many of a stack go in: getMaxAmountToAdd, and canItemBeInBundle, and what fits a patch.
    u32 room_for(const ItemStack& s) const;
    // tryInsert: as many as go in are taken off `s`, and lie on top of the rest. How many.
    u32 insert(ItemStack& s);
    // removeOne: the stack that is picked, or the one on top, all of it. False: there is none.
    bool take(ItemStack& out);
    // toggleSelectedItem: that one is picked - none, if it was already, or if there is no such one.
    void toggle(i32 index);

    // "self.set(DataComponents.BUNDLE_CONTENTS, contents.toImmutable())" - what `bundle` is then.
    ItemStack write(const ItemStack& bundle) const;

    const std::vector<ItemStack>& items() const { return items_; }
    Fraction weight() const { return weight_; }
    i32 picked() const { return picked_; }

  private:
    std::vector<ItemStack>::iterator same_as(const ItemStack& s);  // findStackIndex
    std::vector<ItemStack>::const_iterator same_as(const ItemStack& s) const { return const_cast<Bundle*>(this)->same_as(s); }

    std::vector<ItemStack> items_;  // the one on top first
    Fraction weight_;
    i32 picked_ = -1;
    bool shut_ = false;
    // Of the patch the stack would have: what else it says, and what lies in it - but for how many those are.
    u32 other_bytes_ = 0, stack_bytes_ = 0;
};

// BundleItem.toggleSelectedItem: Bundle::toggle of what a stack holds, if it is a bundle. (Vanilla sets the component anew, and
// so empties one whose weight is no fraction at the first touch of the wheel; here that is left to a click that does something.)
void toggle_bundle_pick(ItemStack& s, i32 index);
// "contents == null || contents.isEmpty()"
bool bundle_empty(const ItemStack& s);

// Such a stack as one that lies in a component: ItemStackTemplate.STREAM_CODEC.
void put_template(base::ByteBuf& out, const ItemStack& s);

}  // namespace item
