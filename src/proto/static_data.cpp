// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/static_data.hpp"

#include <cstdlib>

#include "proto/frame.hpp"
#include "proto/gen/current.hpp"
#include "proto/tags.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_BLOBS_HPP

namespace proto {

namespace {

// One registry's packet, made anew out of the jar's (`body`: the id, the key, and the names of the jar's entries, each without a
// word of what it is) and of what packs have brought. The jar's names are taken from there: a filter may have taken one away, and
// the client is told of it all the same, or the numbers behind it would be others.
bool registry_with(std::span<const u8> body, const gen::reg::Registry& r, std::span<const ToldEntry> brought,
                   base::ByteBuf& out) {
    Reader jars(body);
    const auto varint = [&](u32 v) { out.commit(put_varint(out.reserve(kVarIntMaxBytes), v)); };
    const auto string = [&](std::string_view s) { out.commit(put_str(out.reserve(kVarIntMaxBytes + s.size()), s)); };
    varint(jars.varint());
    string(jars.str(~0u));
    const u32 own = jars.varint();
    varint(r.count);
    for (u32 number = 0; number < r.count; ++number) {
        string(number < own ? jars.str(~0u) : r.names[number]);
        if (number < own) jars.u8v();
        const bool told = !brought.empty() && brought.front().number == number;
        out.commit(put_u8(out.reserve(1), told));
        if (told) {
            out.append(brought.front().what.data(), brought.front().what.size());
            brought = brought.subspan(1);
        } else if (number >= own) {
            return false;  // (a client that is told of it and not what it is has no copy of its own to look into)
        }
    }
    return jars.ok && brought.empty();
}

}  // namespace

bool build_config_burst(base::ByteBuf& out, i32 threshold, const ToldEntries& brought, const Tags* tags, std::string& err) {
    Reader r(gen::kRegistryDataBlob, sizeof gen::kRegistryDataBlob);
    const u32 count = r.varint();
    base::ByteBuf made;
    for (u32 i = 0; i < count; ++i) {
        const u32 len = r.varint();
        std::span<const u8> body = r.bytes(len);
        if (!r.ok) std::abort();  // generated data is corrupt: refuse to start
        Reader named(body);
        named.varint();
        const gen::reg::Registry* const registry = gen::reg::registry_named(named.str(~0u));
        const usize at = static_cast<usize>(registry - gen::reg::registries);
        const std::span<const ToldEntry> its =
            at < brought.size() ? std::span<const ToldEntry>(brought[at]) : std::span<const ToldEntry>();
        if (UNLIKELY(!its.empty() || registry->count != registry->jar)) {
            made.clear();
            if (!registry_with(body, *registry, its, made)) {
                err = "What a client is told of " + std::string(registry->key) +
                      " does not say what each of its entries is: a mistake in this server";
                return false;
            }
            body = {made.data, made.len};
        }
        if (!frame_raw(out, threshold, body)) {
            err = "What the data packs add to " + std::string(registry->key) + " is " + std::to_string(body.size()) +
                  " bytes with all there is of it: more than a client takes in one packet";
            return false;
        }
    }
    if (LIKELY(!tags)) return frame_raw(out, threshold, {gen::kTagsBlob, sizeof gen::kTagsBlob});
    made.clear();
    Reader jars(gen::kTagsBlob, sizeof gen::kTagsBlob);
    made.commit(put_varint(made.reserve(kVarIntMaxBytes), jars.varint()));
    made.append(tags->body().data(), tags->body().size());
    if (frame_raw(out, threshold, {made.data, made.len})) return true;
    err = "The tags are " + std::to_string(made.len) +
          " bytes with those of the data packs: more than a client takes in one packet";
    return false;
}

std::span<const u8> tags_body() {
    Reader r(gen::kTagsBlob, sizeof gen::kTagsBlob);
    r.varint();
    return {r.p, r.remaining()};
}
std::span<const u8> tags_not_told() { return {gen::kTagsNotToldBlob, sizeof gen::kTagsNotToldBlob}; }
std::span<const u8> item_defaults() { return {gen::kItemDefaultsBlob, sizeof gen::kItemDefaultsBlob}; }

}  // namespace proto
