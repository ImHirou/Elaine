// SPDX-License-Identifier: GPL-3.0-or-later
// Command storages, and their file (server/commands/storages.hpp):
//
//   u8 version
//   VarInt n, each: its identifier (VarInt how many bytes, the bytes), VarInt how many bytes, those: a compound in the network
//   form (type, payload)
#include "server/commands/storages.hpp"

#include "base/log.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "proto/wire.hpp"
#include "server/save/files.hpp"

namespace server {

namespace {

constexpr u8 kVersion = 1;

void put_varint(base::ByteBuf& out, u32 v) {
    u8* p = out.reserve(proto::kVarIntMaxBytes);
    out.commit(proto::put_varint(p, v));
}

}  // namespace

std::shared_ptr<const StoredTag> StoredTag::of(base::ByteBuf&& bytes) {
    const auto made = std::make_shared<StoredTag>(std::move(bytes));
    // (Read in its place: a Tag goes by where its Doc is.)
    if (made->doc.parse({made->bytes.data, made->bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        made->root().type != nbt::kCompound)
        return nullptr;
    return made;
}

Storages::Space* Storages::space(std::string_view name, bool make) {
    if (const auto at = spaces_.find(name); at != spaces_.end()) return &at->second;
    return make ? &spaces_[std::string(name)] : nullptr;
}

Storages::Kept Storages::get(std::string_view id) {
    proto::Identifier name;
    if (!proto::parse_identifier(id, name)) return nullptr;
    const std::lock_guard lock(mutex_);
    Space* const s = space(name.ns, false);  // ("getContainer": of a namespace without a file there is none, and none is made)
    if (!s) return nullptr;
    s->asked = true;
    const auto at = s->of.find(name.path);
    return at != s->of.end() ? at->second : nullptr;
}

Storages::Put Storages::put(std::string_view id, const Kept& seen, Kept now) {
    proto::Identifier name;
    if (!proto::parse_identifier(id, name)) return Put::kDone;  // (an argument is one: IdentifierArgument)
    if (now && now->root().size() == 0) now = nullptr;
    if (now && now->bytes.len > kMostOfOne) return Put::kTooLarge;
    Kept before;  // (let go of behind the lock: it may be the last who holds a tag of megabytes)
    const std::lock_guard lock(mutex_);
    Space& s = *space(name.ns, true);  // getOrCreateContainer
    s.asked = true;
    const auto at = s.of.find(name.path);
    if ((at != s.of.end() ? at->second : nullptr) != seen) return Put::kChanged;
    const usize was = seen ? seen->bytes.len : 0, is = now ? now->bytes.len : 0;
    if (is > was && bytes_ - was + is > kMostTogether) return Put::kTooLarge;
    bytes_ = bytes_ - was + is;
    dirty_ |= now != seen;
    if (at == s.of.end()) {
        if (now) s.of.emplace(std::string(name.path), std::move(now));
    } else {
        before = std::move(at->second);
        if (now)
            at->second = std::move(now);
        else
            s.of.erase(at);
    }
    return Put::kDone;
}

std::vector<std::string> Storages::keys() {
    std::vector<std::string> out;
    const std::lock_guard lock(mutex_);
    for (const auto& [name, s] : spaces_)
        if (s.asked)
            for (const auto& [path, tag] : s.of) out.push_back(name + ":" + path);
    return out;
}

bool Storages::save(base::ByteBuf& out) {
    std::vector<std::pair<std::string, Kept>> all;  // (as they are now; written out with nobody waiting)
    {
        const std::lock_guard lock(mutex_);
        if (!dirty_) return false;
        dirty_ = false;
        for (const auto& [name, s] : spaces_)
            for (const auto& [path, tag] : s.of) all.emplace_back(name + ":" + path, tag);
    }
    out.append(&kVersion, 1);
    put_varint(out, static_cast<u32>(all.size()));
    for (const auto& [id, tag] : all) {
        put_varint(out, static_cast<u32>(id.size()));
        out.append(id.data(), id.size());
        put_varint(out, tag->bytes.len);
        out.append(tag->bytes.data, tag->bytes.len);
    }
    return true;
}

void Storages::unsaved() {
    const std::lock_guard lock(mutex_);
    dirty_ = true;
}

bool Storages::read(std::span<const u8> bytes) {
    proto::Reader r(bytes);
    if (r.u8v() != kVersion) return false;
    const u32 n = r.varint();
    std::map<std::string, Space, std::less<>> spaces;
    usize together = 0;
    for (u32 i = 0; r.ok && i < n; ++i) {
        const auto part = [&] {
            const u32 size = r.varint();
            if (size > r.remaining()) r.ok = false;
            return r.ok ? r.bytes(size) : std::span<const u8>();
        };
        const std::span<const u8> id = part(), tag = part();
        proto::Identifier name;
        if (!r.ok || !proto::parse_identifier({reinterpret_cast<const char*>(id.data()), id.size()}, name)) return false;
        base::ByteBuf own;
        own.append(tag.data(), tag.size());
        Kept kept = StoredTag::of(std::move(own));
        if (!kept) return false;
        together += tag.size();
        spaces[std::string(name.ns)].of.insert_or_assign(std::string(name.path), std::move(kept));
    }
    if (!r.done()) return false;  // (a file that is cut off where a count stands, too: it read as one of nothing)
    const std::lock_guard lock(mutex_);
    spaces_ = std::move(spaces);
    bytes_ = together;
    dirty_ = false;
    return true;
}

// CommandStorage.Container.CODEC: `contents`, a map of compounds by paths. (One entry that is none is an error of the whole to
// vanilla, which then has no such namespace; here it is one entry less.)
u32 Storages::import(std::string_view space_name, nbt::Tag data) {
    u32 left = 0;
    const nbt::Tag contents = data.get("contents");
    if (contents.type != nbt::kCompound) return 1;
    for (const nbt::Tag e : contents.entries()) {
        const std::string id = std::string(space_name) + ":" + nbt::to_utf8(e.name());
        proto::Identifier name;
        base::ByteBuf bytes;
        nbt::Writer w(bytes);
        w.root(nbt::kCompound);
        w.put_raw(e.bytes());
        Kept kept = e.type == nbt::kCompound && proto::parse_identifier(id, name) && name.ns == space_name
                        ? StoredTag::of(std::move(bytes))
                        : nullptr;
        if (!kept || put(id, get(id), std::move(kept)) != Put::kDone) ++left;
    }
    return left;
}

// ---------------------------------------------------------------------------- the file

std::string storages_file(const std::string& world_dir) { return world_dir + "/storages.bin"; }

void load_storages(const std::string& world_dir, Storages& storages) {
    if (world_dir.empty()) return;
    const std::string path = storages_file(world_dir);
    std::vector<u8> bytes;
    if (!file_there(path, bytes)) return;
    if (!storages.read(bytes)) set_aside(path, "the command storages begin empty");
}

}  // namespace server
