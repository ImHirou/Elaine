// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/patched.hpp"

namespace item {

Sound read_sound(proto::Reader& in) {
    const u32 holder = in.varint();
    if (holder != 0) return Sound::of(holder - 1);
    Sound s;
    s.name = in.str(~0u);
    s.fixed = in.u8v() != 0;
    if (s.fixed) s.range = in.f32();
    return s;
}

Holders::Holders(proto::Reader& in, std::string_view registry) : registry_(registry) {
    const u32 n = in.varint();
    if (n == 0) {
        tag_ = in.str(~0u);
        return;
    }
    const u8* const first = in.p;
    for (u32 i = 1; i < n && in.ok; ++i) in.varint();
    if (in.ok) ids_ = {first, in.p};
}

bool Holders::has(u32 id) const {
    if (!tag_.empty()) return tag_holds(registry_, tag_, id);
    for (proto::Reader in(ids_); in.remaining() > 0;)
        if (in.varint() == id) return true;
    return false;
}

}  // namespace item
