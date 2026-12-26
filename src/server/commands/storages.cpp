// SPDX-License-Identifier: GPL-3.0-or-later
// Command storages, and their file (server/commands/storages.hpp):
//
//   u8 version
//   VarInt n, each: its identifier (VarInt how many bytes, the bytes), VarInt how many bytes, those: a compound in the network
//   form (type, payload)
#include "server/commands/storages.hpp"

#include <algorithm>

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

Storages::Storage* Storages::find(std::string_view id, bool ask) {
    proto::Identifier name;
    if (!proto::parse_identifier(id, name)) return nullptr;
    const auto space = spaces_.find(name.ns);  // ("getContainer": of a namespace without a file there is none, and none is made)
    if (space == spaces_.end()) return nullptr;
    space->second.asked |= ask;
    const auto at = space->second.of.find(name.path);
    return at != space->second.of.end() ? &at->second : nullptr;
}

Storages::Look Storages::look(std::string_view id) {
    Look look(mutex_);
    if (const Storage* const s = find(id, true)) look.tag = &s->tag;
    return look;
}

Storages::Changing::Changing(Storages& all, std::string_view id, nbt::Edit& edit) : all_(all), lock_(all.mutex_), edit_(edit) {
    proto::Identifier name;
    proto::parse_identifier(id, name);  // (an argument is one: IdentifierArgument)
    space_ = name.ns, path_ = name.path;
    there_ = all.find(id, true);
    if (!there_) fresh_.tag = nbt::Tree::empty(nbt::kCompound), fresh_.weighs = 1;
    Storage& s = there_ ? *there_ : fresh_;
    was_ = there_ ? there_->weighs : 0;
    const usize others = all.weighs_ - was_;
    edit.begin(s.tag, s.weighs, std::min(kMostOfOne, kMostTogether - std::min(others, kMostTogether)));
}

void Storages::Changing::done(bool set) {
    if (!set && !(there_ && edit_.touched())) return;
    Storage& s = there_ ? *there_ : fresh_;
    s.weighs = edit_.weighs();
    // "if (contents.isEmpty()) this.storage.remove(id)"
    const bool gone = set && s.tag.size() == 0;
    if (!there_ && gone) return;
    all_.dirty_ = true;
    all_.weighs_ += (gone ? 0 : s.weighs) - was_;
    if (gone) {
        auto& of = all_.spaces_.find(space_)->second.of;
        of.erase(of.find(path_));
    } else if (!there_) {
        Space& space = all_.spaces_[std::string(space_)];  // getOrCreateContainer
        space.asked = true;
        space.of.emplace(std::string(path_), std::move(fresh_));
    }
}

bool Storages::put(std::string_view id, nbt::Tag now) {
    proto::Identifier name;
    if (now.type != nbt::kCompound || !proto::parse_identifier(id, name)) return false;
    Storage made, before;  // (both are made, and let go of, with nobody waiting)
    made.tag = nbt::Tree(now, made.weighs);
    const std::lock_guard lock(mutex_);
    Space& space = spaces_[std::string(name.ns)];  // getOrCreateContainer
    space.asked = true;
    const auto at = space.of.find(name.path);
    const usize was = at != space.of.end() ? at->second.weighs : 0;
    const usize is = made.tag.size() != 0 ? made.weighs : 0;
    if (is > kMostOfOne || (is > was && weighs_ - was + is > kMostTogether)) return false;
    weighs_ = weighs_ - was + is;
    dirty_ |= was != 0 || is != 0;
    if (at != space.of.end()) before = std::move(at->second);
    if (is != 0)
        space.of.insert_or_assign(std::string(name.path), std::move(made));
    else if (at != space.of.end())
        space.of.erase(at);
    return true;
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
    std::vector<std::string> all;
    usize weighs = 0;
    {
        const std::lock_guard lock(mutex_);
        if (!dirty_) return false;
        dirty_ = false;
        weighs = weighs_;
        for (const auto& [name, s] : spaces_)
            for (const auto& [path, tag] : s.of) all.push_back(name + ":" + path), weighs += all.back().size() + 16;
    }
    // One at a time: whoever wants to write one of them meanwhile waits for one at the most.
    base::ByteBuf body, one;
    body.reserve(weighs);
    u32 n = 0;
    for (const std::string& id : all) {
        one.clear();
        {
            const std::lock_guard lock(mutex_);
            const Storage* const s = find(id, false);
            if (!s) continue;  // (it has gone since, and there is another change to be written)
            one.reserve(1 + s->weighs);
            nbt::Writer(one).root(nbt::kCompound);
            s->tag.write(one);
        }
        put_varint(body, static_cast<u32>(id.size()));
        body.append(id.data(), id.size());
        put_varint(body, one.len);
        body.append(one.data, one.len);
        ++n;
    }
    out.append(&kVersion, 1);
    put_varint(out, n);
    out.append(body.data, body.len);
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
    nbt::Doc doc;
    for (u32 i = 0; r.ok && i < n; ++i) {
        const auto part = [&] {
            const u32 size = r.varint();
            if (size > r.remaining()) r.ok = false;
            return r.ok ? r.bytes(size) : std::span<const u8>();
        };
        const std::span<const u8> id = part(), tag = part();
        proto::Identifier name;
        if (!r.ok || !proto::parse_identifier({reinterpret_cast<const char*>(id.data()), id.size()}, name)) return false;
        if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
            return false;
        Storage kept;
        kept.tag = nbt::Tree(doc.root(), kept.weighs);
        together += kept.weighs;
        spaces[std::string(name.ns)].of.insert_or_assign(std::string(name.path), std::move(kept));
    }
    if (!r.done()) return false;  // (a file that is cut off where a count stands, too: it read as one of nothing)
    const std::lock_guard lock(mutex_);
    spaces_ = std::move(spaces);
    weighs_ = together;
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
        const bool named = proto::parse_identifier(id, name) && name.ns == space_name;
        if (!named || !put(id, e)) ++left;
    }
    return left;
}

// ---------------------------------------------------------------------------- the file

std::string storages_file(const std::string& world_dir) { return world_dir + "/storages.bin"; }

void load_storages(const std::string& world_dir, Storages& storages, bool writes) {
    if (world_dir.empty()) return;
    const std::string path = storages_file(world_dir);
    std::vector<u8> bytes;
    if (!file_there(path, bytes)) return;
    if (!storages.read(bytes)) set_aside(path, "the command storages begin empty", writes);
}

}  // namespace server
