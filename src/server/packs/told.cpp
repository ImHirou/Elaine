// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/told.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <span>

#include "base/buf.hpp"
#include "nbt/ops.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/json.hpp"
#include "server/packs/own.hpp"

namespace server::packs {

namespace {

namespace reg = proto::reg;

// What of a file is the server's alone: what the codec a registry is told by (RegistryDataLoader.SYNCHRONIZED_REGISTRIES) does
// not have of the one its files are read by - NETWORK_CODEC and DIRECT_CODEC of a class.
struct ServersOwn {
    std::string_view folder, field;
};
constexpr ServersOwn kServersOwn[] = {
    {"wolf_variant", "spawn_conditions"},
    {"pig_variant", "spawn_conditions"},
    {"cow_variant", "spawn_conditions"},
    {"chicken_variant", "spawn_conditions"},
    {"frog_variant", "spawn_conditions"},
    {"cat_variant", "spawn_conditions"},
    {"zombie_nautilus_variant", "spawn_conditions"},
    // (Nobody here has read what one does (read/enchantments.cpp), and a mistake in it would keep every client out.)
    {"enchantment", "effects"},
};
// ...and what of one of the jar's is not said of an entry that is nothing: what it is called, and what it does.
constexpr std::string_view kCalled[] = {"description", "title"}, kNotOfNothing[] = {"author", "effects"};

// `what` without what is the server's own. `nothing`: as an entry of that name which is nothing.
std::vector<u8> as_told(std::string_view folder, nbt::Tag what, std::string_view nothing = {}) {
    base::ByteBuf out;
    nbt::Writer w(out);
    if (what.type != nbt::kCompound) {
        w.root(what.type);
        w.put_raw(what.bytes());
        return {out.data, out.data + out.len};
    }
    w.root(nbt::kCompound);
    for (const nbt::Tag e : what.entries()) {
        const std::string_view name = e.name();
        if (std::ranges::any_of(kServersOwn, [&](const ServersOwn& own) { return own.folder == folder && own.field == name; }))
            continue;
        if (!nothing.empty() && std::ranges::find(kNotOfNothing, name) != std::end(kNotOfNothing)) continue;
        if (!nothing.empty() && std::ranges::find(kCalled, name) != std::end(kCalled))
            w.put_string(name, nothing);
        else
            w.put_raw(name, e.type, e.bytes());
    }
    w.end_compound();
    return {out.data, out.data + out.len};
}

// The same tag with its entries in the order of the HashMap that vanilla writes them out of.
std::vector<u8> as_written(nbt::Tag tag) {
    base::ByteBuf out;
    nbt::Writer(out).root(tag.type);
    nbt::write_map_order(tag, out);
    return {out.data, out.data + out.len};
}

}  // namespace

bool Told::keep(std::string_view folder, std::string_view id, std::span<const u8> what, std::string& why) {
    const reg::Registry* const r = reg::registry_named(folder);
    if (!r || !r->told) return true;
    const u32 number = reg::find(*r, id);
    if (number == reg::kGone) return true;
    nbt::Doc doc;
    if (doc.parse(what, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
        return why = "What a client is told of it is no tag", false;
    const std::vector<u8> told = as_told(folder, doc.root());
    if (doc.parse(told, nbt::Form::kNameless, nbt::kUntrusted) != nbt::Error::kNone)
        return why = "It is more than a client can be told of one entry: 2097152 bytes of memory, 512 deep", false;
    kept_.resize(reg::kRegistries);
    kept_[static_cast<usize>(r - reg::registries)].push_back({number, as_written(doc.root())});
    return true;
}

bool Told::all(proto::ToldEntries& out, std::string& err) {
    std::optional<OwnPack> jar;
    for (u32 at = 0; at < reg::kRegistries; ++at) {
        const reg::Registry& r = reg::registries[at];
        if (LIKELY(!r.told || !r.absent)) continue;
        const std::string_view folder = r.key.substr(std::string_view("minecraft:").size());
        // (Of one of the jar's a client is told the name, and has what it was.)
        for (u32 number = r.jar; number < r.count; ++number) {
            if (reg::has(r, number)) continue;
            if (!jar) jar.emplace();
            Json json;
            base::ByteBuf tag;
            nbt::Doc doc;
            std::string why = "the jar has nothing of it";
            const u32 kind = jar->kind_of(folder);
            if (kind == OwnPack::kNone || jar->kinds()[kind].names.empty() || !json.parse(jar->text(kind, 0), why) ||
                !to_tag(json.root(), tag, why) ||
                doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
                err = "What a client is told of " + std::string(r.names[number]) + " of " + std::string(r.key) +
                      ", whose file is wrong, cannot be made: " + why;
                return false;
            }
            kept_.resize(reg::kRegistries);
            const std::vector<u8> told = as_told(folder, doc.root(), r.names[number]);
            if (doc.parse(told, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return err = "it is no tag", false;
            kept_[at].push_back({number, as_written(doc.root())});
        }
    }
    for (std::vector<proto::ToldEntry>& of : kept_) std::ranges::sort(of, {}, &proto::ToldEntry::number);
    out = std::move(kept_);
    kept_.clear();
    return true;
}

}  // namespace server::packs
