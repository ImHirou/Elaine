// SPDX-License-Identifier: GPL-3.0-or-later
// What a patch says of the components the server acts by - what is eaten, worn, mined with -, read where it is acted on.
//
// An item's own components are rows of the generated tables, and that is what is asked of nearly every stack. One whose patch
// sets such a component is read here, from the bytes its StreamCodec writes, by the accessor of that component (item/food.hpp,
// tool.hpp, combat.hpp, stack.hpp) and by nobody else: the row, or this. What is read of a value is bounded where it is read -
// whoever is in creative mode decides how long a list is, and it is gone through again with every bite and every hit.
#pragma once

#include <span>
#include <string_view>

#include "base/types.hpp"
#include "item/components.hpp"
#include "proto/tags.hpp"

namespace item {

// Holder<SoundEvent>: an entry of the registry - or, of a patch, an event that is written out: the name of a sound, and how far
// it is heard where it says so (SoundEvent.fixedRange). The name lies in the patch and is good for as long as somebody has that.
struct Sound {
    static constexpr u32 kNone = ~0u;
    u32 id = kNone;         // a sound_event; kNone: `name` is it, or there is none
    std::string_view name;  // "minecraft:entity.generic.eat"
    bool fixed = false;     // it has a range of its own:
    float range = 0.0f;
    explicit operator bool() const { return id != kNone || !name.empty(); }
    static Sound of(u32 id) {
        Sound s;
        s.id = id;
        return s;
    }
    // ...and of a row of the generated tables, where 65535 is none.
    static Sound of_row(u16 id) { return of(id == 0xFFFF ? kNone : id); }
};
Sound read_sound(proto::Reader& in);
// Optional<Holder<SoundEvent>>
inline Sound read_optional_sound(proto::Reader& in) { return in.u8v() ? read_sound(in) : Sound{}; }

// ResolvableInt, ResolvableFloat: a number, or the name of one - a context_int_provider or a context_float_provider - that is
// worked out where the stack is used, by the block it is used in (Game::Tables::resolved). The name lies in the patch.
struct Resolvable {
    u32 bits = 0;           // the number: an i32, or a float's bits
    std::string_view name;  // ...where this is empty
};
inline Resolvable read_resolvable(proto::Reader& in) {
    if (in.u8v()) return {in.be32(), {}};
    return {0, in.str(~0u)};
}

// HolderSet (ByteBufCodecs.holderSet): a tag by its name, or entries one by one - which a stack has no more of than their
// registry has (item/components.cpp).
class Holders {
  public:
    Holders() = default;  // of nothing
    Holders(proto::Reader& in, std::string_view registry);
    // The two ways to go by one (proto::Tags::Use): is it in there - and fn(entry) for each that is, or last was.
    bool has(u32 id) const;
    template <class Fn>
    void each(Fn&& fn) const {
        if (!tag_.empty()) {
            if (const proto::Tags::Tag* const its = proto::tags().find(registry_, tag_, proto::Tags::Use::kWalked))
                for (const u32 id : its->members) fn(id);
            return;
        }
        for (proto::Reader in(ids_); in.remaining() > 0;) fn(in.varint());
    }

  private:
    std::string_view registry_, tag_;
    std::span<const u8> ids_;  // a VarInt each
};
// Optional<HolderSet>: `there` says whether it is.
inline Holders read_optional_holders(proto::Reader& in, std::string_view registry, bool& there) {
    there = in.u8v() != 0;
    return there ? Holders(in, registry) : Holders{};
}

}  // namespace item
