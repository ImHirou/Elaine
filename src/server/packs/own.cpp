// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/own.hpp"

#include <algorithm>
#include <cstdlib>
#include <span>

#include "proto/gen/current.hpp"
#include "proto/wire.hpp"
#include "world/region.hpp"

#include PROTO_GEN_VANILLA_PACK_HPP

namespace server::packs {

namespace {

constexpr std::string_view kMagic = "the jar's data pack\n";

void good(bool ok) {
    if (!ok) std::abort();  // generated data is corrupt
}

std::unique_ptr<char[]> unpacked(std::span<const u8> packed, usize size) {
    auto out = std::make_unique_for_overwrite<char[]>(size);
    good(world::inflate_bytes(packed, reinterpret_cast<u8*>(out.get()), size));
    return out;
}
proto::Reader reader(const std::unique_ptr<char[]>& of, usize size) { return {reinterpret_cast<const u8*>(of.get()), size}; }

}  // namespace

struct OwnPack::Texts {
    std::span<const u8> packed;
    usize size = 0;
    mutable std::unique_ptr<char[]> all;              // null: nobody has read one yet
    mutable std::vector<std::string_view> each = {};  // by file
};

OwnPack::OwnPack() {
    proto::Reader in(proto::gen::kVanillaPack, sizeof proto::gen::kVanillaPack);
    const std::span<const u8> magic = in.bytes(kMagic.size());
    good(in.ok && std::equal(magic.begin(), magic.end(), kMagic.begin()));
    const u32 n = in.varint();
    std::vector<u32> files, lengths;
    for (u32 i = 0; i < n && in.ok; ++i) {
        OwnKind& k = kinds_.emplace_back();
        k.folder = in.str(~0u);
        k.ending = in.str(~0u);
        files.push_back(in.varint());
        texts_.push_back({{}, in.varint(), nullptr});
        k.rows = texts_.back().size == 0;
        lengths.push_back(in.varint());
    }
    const u32 size = in.varint(), packed = in.varint();
    const std::span<const u8> names = in.bytes(packed);
    for (usize i = 0; i < kinds_.size(); ++i) texts_[i].packed = in.bytes(lengths[i]);
    good(in.ok && in.remaining() == 0);

    names_ = unpacked(names, size);
    proto::Reader of = reader(names_, size);
    const auto kind_of_file = [&](std::string_view path) {
        const auto at = std::find_if(kinds_.begin(), kinds_.end(), [&](const OwnKind& k) {
            return path.size() > k.folder.size() && path[k.folder.size()] == '/' && path.starts_with(k.folder);
        });
        good(at != kinds_.end());
        return static_cast<u32>(at - kinds_.begin());
    };
    for (usize i = 0; i < kinds_.size(); ++i) {
        OwnKind& k = kinds_[i];
        k.names.reserve(files[i]);
        for (u32 f = 0; f < files[i]; ++f) k.names.push_back(of.str(~0u));
        for (u32 t = of.varint(); t > 0 && of.ok; --t) {
            const std::string_view path = of.str(~0u);
            k.tags.push_back({path, kind_of_file(path)});
        }
    }
    good(of.ok && of.remaining() == 0);
}

OwnPack::~OwnPack() = default;

PackFiles::Texts feature_files(std::string_view id) {
    PackFiles::Texts out;
    if (id != "trade_rebalance") return out;
    constexpr std::string_view kOfAFeature = "a pack that lies in the jar's\n";
    proto::Reader in(proto::gen::kTradeRebalance, sizeof proto::gen::kTradeRebalance);
    const std::span<const u8> magic = in.bytes(kOfAFeature.size());
    good(in.ok && std::equal(magic.begin(), magic.end(), kOfAFeature.begin()));
    const u32 size = in.varint(), packed = in.varint();
    const std::unique_ptr<char[]> texts = unpacked(in.bytes(packed), size);
    good(in.ok && in.remaining() == 0);
    proto::Reader of = reader(texts, size);
    while (of.ok && of.remaining() > 0) {
        const std::string_view path = of.str(~0u);
        out.emplace_back(path, of.str(~0u));
    }
    good(of.ok);
    return out;
}

u32 OwnPack::kind_of(std::string_view folder) const {
    const auto at = std::find_if(kinds_.begin(), kinds_.end(), [&](const OwnKind& k) { return k.folder == folder; });
    return at != kinds_.end() ? static_cast<u32>(at - kinds_.begin()) : kNone;
}

std::string_view OwnPack::text(u32 kind, u32 file) const {
    const Texts& t = texts_[kind];
    if (kinds_[kind].rows) return {};
    if (!t.all) {
        t.all = unpacked(t.packed, t.size);
        proto::Reader of = reader(t.all, t.size);
        t.each.reserve(kinds_[kind].names.size());
        for (usize i = 0; i < kinds_[kind].names.size(); ++i) t.each.push_back(of.str(~0u));
        good(of.ok && of.remaining() == 0);
    }
    return t.each[file];
}

OwnFiles OwnPack::take(u32 kind) {
    const std::vector<std::string_view>& names = kinds_[kind].names;
    usize size = 0;
    for (const std::string_view name : names) size += name.size();
    OwnFiles out;
    out.names = std::make_unique_for_overwrite<char[]>(size);
    out.all.reserve(names.size());
    char* to = out.names.get();
    for (u32 i = 0; i < names.size(); ++i) {
        out.all.push_back({{to, names[i].size()}, text(kind, i)});
        to = std::copy(names[i].begin(), names[i].end(), to);
    }
    out.texts = std::move(texts_[kind].all);
    texts_[kind].each.clear();
    return out;
}

}  // namespace server::packs
