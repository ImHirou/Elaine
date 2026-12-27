// SPDX-License-Identifier: GPL-3.0-or-later
// Stacks and components for tests: the bytes a client sends, put together by hand, and tags as the SNBT a command would carry.
#pragma once

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "item/codec.hpp"
#include "item/stack.hpp"
#include "nbt/snbt.hpp"
#include "proto/varint.hpp"

namespace stack_bytes {

using Bytes = std::vector<u8>;

inline Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
inline Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, proto::put_varint(buf, v)};
}
inline Bytes f32(float f) {
    const u32 v = std::bit_cast<u32>(f);
    return {static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v)};
}
inline Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }

// One component's value as a client sends it: what is kept of it, or "malformed" / "unsupported" and nothing.
struct Kept {
    item::Verdict verdict;
    Bytes value;
};
inline Kept kept(u32 type, const Bytes& sent) {
    const Bytes in = vi(1) + vi(0) + vi(type) + vi(static_cast<u32>(sent.size())) + sent;
    proto::Reader r(in.data(), in.size());
    item::PatchId id = 0;
    Kept out{item::patches().read_untrusted(r, id), {}};
    if (id) {
        const auto found = item::patches().find(id, type);
        out.value.assign(found.value.begin(), found.value.end());
        item::patches().release(id);
    }
    return out;
}
inline void expect_kept(u32 type, const Bytes& sent, const Bytes& expected) {
    const Kept k = kept(type, sent);
    EXPECT_EQ(k.verdict, item::Verdict::kOk) << "component " << type;
    EXPECT_EQ(k.value, expected) << "component " << type;
}

// `f` of the tag that `snbt` is.
template <class F>
auto with_tag(std::string_view snbt, F&& f) {
    base::ByteBuf tag;
    nbt::SnbtError why;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    return f(doc.root());
}
// The component as its Codec writes it again after reading `snbt`; "malformed" / "unsupported".
inline std::string through(u32 type, std::string_view snbt) {
    return with_tag(snbt, [&](nbt::Tag t) -> std::string {
        base::ByteBuf wire, back;
        const item::Verdict v = item::value_from_nbt(type, t, wire);
        if (v != item::Verdict::kOk) return v == item::Verdict::kMalformed ? "malformed" : "unsupported";
        nbt::Writer w(back);
        w.root(nbt::kCompound);
        item::value_to_nbt(type, {wire.data, wire.len}, w, "v");
        w.end_compound();
        nbt::Doc out;
        EXPECT_EQ(out.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::string text;
        nbt::print_snbt(out.root().get("v"), text);
        return text;
    });
}
// What a click's hash of it is (item::value_hash).
inline u32 hash_of(u32 type, std::string_view snbt) {
    return with_tag(snbt, [&](nbt::Tag t) {
        base::ByteBuf wire;
        u32 hash = 0;
        EXPECT_EQ(item::value_from_nbt(type, t, wire), item::Verdict::kOk) << snbt;
        EXPECT_TRUE(item::value_hash(type, {wire.data, wire.len}, hash));
        return hash;
    });
}
// A stack out of its tag: "{id:stone,count:3,components:{...}}".
inline item::ItemStack stack(std::string_view snbt) {
    return with_tag(snbt, [&](nbt::Tag t) {
        item::ItemStack s;
        EXPECT_EQ(item::stack_from_nbt(t, s), item::Verdict::kOk) << snbt;
        return s;
    });
}

}  // namespace stack_bytes
