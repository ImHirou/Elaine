// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/resources.hpp"

#include <algorithm>
#include <set>

#include "base/log.hpp"
#include "proto/identifier.hpp"
#include "server/packs/kinds.hpp"

namespace server::packs {

Resources::Resources(std::vector<Pack> packs, const std::atomic<bool>* give_up)
    : packs_(std::move(packs)), give_up_(give_up), open_(packs_.size()) {
    const auto own = std::find_if(packs_.begin(), packs_.end(), [](const Pack& p) { return p.id == kVanilla; });
    if (own != packs_.end()) own_ = static_cast<i32>(own - packs_.begin());
    for (u32 p = 0; p < packs_.size() && !given_up(); ++p)
        if (!packs_[p].path.empty()) push(p);
}

Resources::~Resources() = default;

// One more pack on top.
void Resources::push(u32 number) {
    const Pack& pack = packs_[number];
    std::string why;
    auto files = std::make_unique<PackFiles>();
    if (!pack.archive) {
        files->open_folder(pack.path);
    } else if (!files->open_archive(pack.path, why)) {
        LOG_ERROR("Failed to open pack %s: %s", pack.path.c_str(), why.c_str());
        return;
    }

    // Its `filter`, ahead of what it holds itself: what of the packs below it is not there any more (PackEntry.filterAll).
    PackFile meta;
    std::string bytes;
    if (Filter filter; files->find("pack.mcmeta", meta)) {
        if (!files->read(meta, may_, bytes, why) || !read_filter(bytes, filter, why)) {
            LOG_ERROR("Failed to get filter section from pack %s: %s", pack.id.c_str(), why.c_str());
        } else if (!filter.blocks.empty()) {
            std::erase_if(files_, [&](const auto& one) { return filter.blocks_file(one.first.space, one.first.path); });
            if (static_cast<i32>(number) > own_) over_own_.push_back(std::move(filter));
        }
        why.clear();
    }

    // Its overlays' files ahead of its own, the last overlay's ahead of all (OverlayedPackResources: "putIfAbsent").
    std::map<std::string, PackFile> mine;  // by "<namespace>/<path>"
    for (usize i = pack.overlays.size() + 1; i-- > 0;) {
        const std::string under = i == 0 ? "data/" : pack.overlays[i - 1] + "/data/";
        std::vector<PackFile> listed;
        files->list(under, listed, why);
        if (!why.empty()) LOG_ERROR("%s: %s", pack.id.c_str(), why.c_str());
        why.clear();
        for (PackFile& f : listed) mine.try_emplace(f.path.substr(under.size()), std::move(f));
    }
    std::set<std::string, std::less<>> bad;
    for (auto& [name, file] : mine) {
        const usize slash = name.find('/');
        if (slash == std::string::npos) continue;  // (vanilla: "Non-directory entry {} found in namespace directory, rejecting")
        const std::string_view space = std::string_view(name).substr(0, slash), path = std::string_view(name).substr(slash + 1);
        proto::Identifier id;
        if (space.empty() || !proto::parse_identifier(std::string(space) + ":", id)) {
            if (bad.emplace(space).second)
                LOG_WARN("Non [a-z0-9_.-] character in namespace %.*s in pack %s, ignoring", static_cast<int>(space.size()),
                         space.data(), pack.id.c_str());
            continue;
        }
        if (!proto::parse_identifier(std::string(space) + ":" + std::string(path), id)) {
            // (Said of what is looked for: vanilla never lists the folders it does not know.)
            if (kind_of(path))
                LOG_WARN("Invalid path in pack: %.*s:%.*s, ignoring", static_cast<int>(space.size()), space.data(),
                         static_cast<int>(path.size()), path.data());
            continue;
        }
        files_[{std::string(path), std::string(space)}].push_back({number, std::move(file)});
    }
    open_[number] = std::move(files);
}

std::span<const Resources::Resource> Resources::stack(std::string_view space, std::string_view path) const {
    const auto at = files_.find({std::string(path), std::string(space)});
    return at == files_.end() ? std::span<const Resource>() : std::span<const Resource>(at->second);
}

bool Resources::own_is_blocked(std::string_view space, std::string_view path) const {
    return std::any_of(over_own_.begin(), over_own_.end(), [&](const Filter& f) { return f.blocks_file(space, path); });
}

}  // namespace server::packs
