// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/templates.hpp"

#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "worldgen/template.hpp"

namespace server::packs {

namespace {

constexpr std::string_view kFolder = "structure", kEnding = ".nbt";
constexpr u64 kListed = 50;  // steps of an Allowance

class Source final : public server::Templates::Packs {
  public:
    explicit Source(std::shared_ptr<const Templates> from) : from_(std::move(from)) {}

    Has read(std::string_view id, std::vector<u8>& gzipped, std::string& pack) const override {
        const Templates::One* const one = from_->find(id);
        if (!one) return from_->took_away(id) ? Has::kBlocked : Has::kNone;
        const Templates::Of& of = from_->packs[one->pack];
        pack = of.id;
        std::string bytes, why;
        Allowance may;  // (of this file alone)
        if (!of.files->read(one->file, may, bytes, why)) {
            LOG_ERROR("Couldn't load structure %.*s from the data pack %s: %s", static_cast<int>(id.size()), id.data(),
                      pack.c_str(), why.c_str());
            return Has::kBlocked;
        }
        gzipped.assign(bytes.begin(), bytes.end());
        return Has::kOne;
    }
    u64 length(std::string_view id) const override {
        const Templates::One* const one = from_->find(id);
        return one ? from_->packs[one->pack].files->length(one->file) : 0;
    }
    void each(const std::function<void(std::string_view)>& fn) const override {
        for (const Templates::One& one : from_->all) fn(one.id);
    }
    bool took_away(std::string_view id) const override { return from_->took_away(id); }

  private:
    std::shared_ptr<const Templates> from_;
};

}  // namespace

const Templates::One* Templates::find(std::string_view id) const {
    const auto at =
        std::lower_bound(all.begin(), all.end(), id, [](const One& one, std::string_view name) { return one.id < name; });
    return at != all.end() && at->id == id ? &*at : nullptr;
}
bool Templates::took_away(std::string_view id) const { return std::binary_search(gone.begin(), gone.end(), id); }

std::shared_ptr<const Templates> read_templates(const Resources& all) {
    if (all.has_own() && !all.touched(kFolder)) return nullptr;
    auto made = std::make_shared<Templates>();
    std::vector<i32> place(all.packs().size(), -1);  // in `packs`
    all.each(kFolder, kEnding, [&](std::string id, std::span<const Resources::Resource> stack) {
        const Resources::Resource& top = stack.back();
        if (all.own(top)) return;  // (rows of the program: the jar's pack has their names, and no bytes)
        if (!all.may().step(kListed) || !all.may().keep(sizeof(Templates::One) + id.size() + top.file.path.size())) return;
        if (place[top.pack] < 0) {
            place[top.pack] = static_cast<i32>(made->packs.size());
            made->packs.push_back({all.pack_of(top).id, all.files_of(top)});
        }
        made->all.push_back({std::move(id), static_cast<u32>(place[top.pack]), top.file});
    });
    std::ranges::sort(made->all, {}, &Templates::One::id);
    if (all.has_own())  // (what a filter has taken away of the jar's, and no pack has another of)
        for (u32 i = 0; i < worldgen::template_count() && !all.may().over(); ++i) {
            const std::string id(worldgen::template_name(i));
            const usize colon = id.find(':');
            const std::string path = std::string(kFolder) + "/" + id.substr(colon + 1) + std::string(kEnding);
            if (worldgen::has_template(i) && all.stack(id.substr(0, colon), path).empty()) made->gone.push_back(id);
        }
    std::ranges::sort(made->gone);
    if (made->all.empty() && made->gone.empty()) return nullptr;
    return made;
}

std::shared_ptr<const server::Templates::Packs> source_of(std::shared_ptr<const Templates> from) {
    return from ? std::make_shared<const Source>(std::move(from)) : nullptr;
}

}  // namespace server::packs
