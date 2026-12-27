// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/reading.hpp"

#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/own.hpp"
#include "server/packs/told.hpp"

namespace server::packs {

namespace {
// What a file of JSON costs, in steps of an Allowance: read, made a tag, read again as what it is. And what may be kept of it.
constexpr u64 kJsonByteSteps = 8, kJsonByteKept = 16, kEntryKept = 256;
}  // namespace

void Problems::wrong(std::string_view folder, const Resources::Resource& file, std::string_view id, std::string_view why) {
    const usize colon = id.find(':');
    Wrong& w = all_.emplace_back();
    w.folder = folder, w.id = id, w.what = why;
    w.space = id.substr(0, colon);
    w.path = w.folder + "/" + std::string(id.substr(colon + 1)) + ".json";
    LOG_ERROR("Registry loading errors: in registry minecraft:%s, element %s (%s of %s): %s", w.folder.c_str(), w.id.c_str(),
              file.file.path.c_str(), files_.pack_of(file).id.c_str(), w.what.c_str());
}

void Problems::wrong(std::string_view folder, std::string_view what) {
    Wrong& w = all_.emplace_back();
    w.folder = folder, w.what = what;
    LOG_ERROR("Registry loading errors: in registry minecraft:%s: %s", w.folder.c_str(), w.what.c_str());
}

std::vector<std::string_view> Reading::changed_tags_of(std::string_view folder) const {
    std::vector<std::string_view> out;
    const OwnPack* const jar = changed_tags ? files.jar() : nullptr;
    const u32 kind = jar ? jar->kind_of(folder) : OwnPack::kNone;
    if (kind == OwnPack::kNone) return out;
    const proto::Tags& own = proto::Tags::of_the_jar();
    for (const OwnKind::Tag& tag : jar->kinds()[kind].tags) {
        // ("tags/item/planks", of the folder "tags/item")
        const std::string_view registry = jar->kinds()[tag.kind].folder.substr(std::string_view("tags/").size());
        const std::string key = "minecraft:" + std::string(registry),
                          name = "minecraft:" + std::string(tag.path.substr(jar->kinds()[tag.kind].folder.size() + 1));
        const proto::Tags::Tag* const was = own.find(key, name);
        const proto::Tags::Tag* const now = changed_tags->find(key, name);
        if (was && (!now || now->members != was->members)) out.push_back(was->name);
    }
    return out;
}

void Reading::not_empty(std::string_view folder) const {
    const proto::reg::Registry* const of = proto::reg::registry_named(folder);
    if (of && proto::reg::to_draw(*of) == 0)
        problems.wrong(folder, "Registry must be non-empty: minecraft:" + std::string(folder));
}

void Reading::tell(std::string_view folder, std::string_view id, const Buffers& b) const { told->keep(folder, id, b.doc.root()); }

bool Reading::read(const Resources::Resource& file, Buffers& b, std::string& why) const {
    Allowance& may = files.may();
    if (!files.read(file, b.bytes, why)) return false;
    if (!may.step(kJsonByteSteps * b.bytes.size()) || !may.keep(kEntryKept + kJsonByteKept * b.bytes.size())) {
        why = may.why();
        return false;
    }
    b.tag.clear();
    if (!b.json.parse(b.bytes, why) || !to_tag(b.json.root(), b.tag, why)) return false;
    if (b.doc.parse({b.tag.data, b.tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) return true;
    why = "it is too deep";
    return false;
}

}  // namespace server::packs
