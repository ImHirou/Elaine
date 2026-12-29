// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/stack.hpp"

#include "item/codec.hpp"
#include "proto/registries.hpp"
#include "world/older.hpp"

namespace item {

namespace {

// patch(id): reads what is behind the item.
template <class Patch>
Verdict read(proto::Reader& r, ItemStack& out, const world::older::Numbers* old, Patch&& read_patch) {
    out = {};
    const i32 count = static_cast<i32>(r.varint());
    if (!r.ok) return Verdict::kMalformed;
    if (count <= 0) return Verdict::kOk;  // nothing follows an empty stack
    // Item.STREAM_CODEC: Registry.byIdOrThrow
    const u32 item = world::older::now(old, world::older::Kind::kItem, r.varint());
    if (!r.ok || item >= world::item_count()) return Verdict::kMalformed;
    PatchId patch = 0;
    if (const Verdict v = read_patch(patch); v != Verdict::kOk) return v;
    // The stack owns the patch from here: every way out below gives the reference back.
    // (PatchedDataComponentMap keeps of a patch what differs from the item: so that a stack is
    // equal to another that says the same.)
    ItemStack stack(item, std::min<u32>(static_cast<u32>(count), kMaxCount), item ? sanitized(item, patch) : patch);
    if (item == 0) return Verdict::kOk;  // air is an empty stack whatever else it says, and is not validated
    // validatedStreamCodec encodes what it read with ItemStack.CODEC, whose count is intRange(1, 99).
    if (static_cast<u32>(count) > kMaxCount) return Verdict::kMalformed;
    out = std::move(stack);
    return Verdict::kOk;
}

// put(type, value, out): the bytes of one component.
template <class Put>
void write(base::ByteBuf& out, const ItemStack& s, Put&& put) {
    if (s.empty()) {
        out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), 0));
        return;
    }
    u8* p = out.reserve(4 * proto::kVarIntMaxBytes);
    p = proto::put_varint(p, s.count());
    p = proto::put_varint(p, s.item());
    if (!s.patch()) {
        p = proto::put_varint(p, 0);
        out.commit(proto::put_varint(p, 0));
        return;
    }
    const std::span<const Patches::Entry> entries = patches().entries(s.patch());
    const std::span<const u8> wire = patches().wire(s.patch());
    u32 removed = 0;
    for (const Patches::Entry& e : entries) removed += e.removed;
    p = proto::put_varint(p, static_cast<u32>(entries.size()) - removed);
    out.commit(proto::put_varint(p, removed));
    for (const Patches::Entry& e : entries)
        if (!e.removed) put(e.type, wire.subspan(e.off, e.len));
    for (const Patches::Entry& e : entries)
        if (e.removed) out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), e.type));
}

void put_value(base::ByteBuf& out, u32 type, std::span<const u8> value) {
    u8* p = out.reserve(2 * proto::kVarIntMaxBytes + value.size());
    p = proto::put_varint(p, type);
    p = proto::put_varint(p, static_cast<u32>(value.size()));
    copy_bytes(p, value.data(), value.size());
    out.commit(p + value.size());
}

}  // namespace

Verdict read_untrusted(proto::Reader& r, ItemStack& out) {
    return read(r, out, nullptr, [&](PatchId& patch) { return patches().read_untrusted(r, patch); });
}
Verdict read_kept(proto::Reader& r, ItemStack& out, const world::older::Numbers* old) {
    const proto::Reader begins = r;
    const Verdict v = read(r, out, old, [&](PatchId& patch) { return patches().read_kept(r, patch, old); });
    if (LIKELY(v == Verdict::kOk)) return v;
    // One that is none is none by itself, and what lies behind it is read: each value of a patch says how long it is.
    r = begins;
    if (static_cast<i32>(r.varint()) <= 0) return v;
    r.varint();
    const u32 added = r.varint(), removed = r.varint();
    for (u32 i = 0; i < added && r.ok; ++i) r.varint(), r.bytes(r.varint());
    for (u32 i = 0; i < removed && r.ok; ++i) r.varint();
    return v;
}

void write_untrusted(base::ByteBuf& out, const ItemStack& s) {
    write(out, s, [&](u32 type, std::span<const u8> value) { put_value(out, type, value); });
}

void write_kept(base::ByteBuf& out, const ItemStack& s) {
    if (LIKELY(!proto::reg::apart)) return write_untrusted(out, s);
    base::ByteBuf numbered;
    write(out, s, [&](u32 type, std::span<const u8> value) {
        numbered.clear();
        value_to_file(type, value, numbered);
        put_value(out, type, {numbered.data, numbered.len});
    });
}

}  // namespace item
