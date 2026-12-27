// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/resources.hpp"

#include <algorithm>
#include <set>

#include "base/log.hpp"
#include "proto/identifier.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/own.hpp"

namespace server::packs {

namespace {
constexpr u64 kLaySteps = 100, kLaid = 320;  // a file: some microsecond, and what a map has beside its name
}  // namespace

Resources::Resources(std::vector<Pack> packs, Jars jars, const std::atomic<bool>* give_up, std::array<u64, 3> most)
    : packs_(std::move(packs)), open_(packs_.size()), in_part_(packs_.size()), may_(give_up, most) {
    const auto own = std::find_if(packs_.begin(), packs_.end(), [](const Pack& p) { return p.id == kVanilla; });
    if (own != packs_.end()) own_ = static_cast<i32>(own - packs_.begin()), may_.own_is(static_cast<usize>(own_));
    for (u32 p = 0; p < packs_.size() && !may_.over(); ++p) {
        if (static_cast<i32>(p) == own_)
            push_own(p, jars);
        else if (!packs_[p].path.empty() || packs_[p].of_a_feature() || !packs_[p].texts.empty())
            push(p);
    }
}
Resources::Resources(PackFiles::Texts files) : packs_(1), open_(1), in_part_(1) {
    for (u64 i = 0; i < files.size(); ++i) {
        const std::string& path = files[i].first;
        const std::string_view in_data = std::string_view(path).substr(std::string_view("data/").size());
        const usize slash = in_data.find('/');
        files_[{std::string(in_data.substr(slash + 1)), std::string(in_data.substr(0, slash))}].push_back({0, {path, i}});
    }
    auto open = std::make_shared<PackFiles>();
    open->open_texts(std::move(files));
    open_[0] = std::move(open);
}

Resources::~Resources() = default;

// The jar's own, on top of whatever somebody has laid beneath it.
void Resources::push_own(u32 number, Jars jars) {
    auto files = std::make_unique<PackFiles>();
    files->open_own(jars);
    may_.of(number);
    std::vector<PackFile> listed;
    std::string why;
    files->list("data/", may_, listed, why);
    // (They come in the order they are kept in: each is looked for where the last one is.)
    auto next = files_.begin();
    for (PackFile& f : listed) {
        const std::string_view path = std::string_view(f.path).substr(std::string_view("data/minecraft/").size());
        next = files_.try_emplace(next, Key{std::string(path), "minecraft"});
        next->second.push_back({number, std::move(f)});
        ++next;
    }
    open_[number] = std::move(files);
}

// One more pack on top.
void Resources::push(u32 number) {
    const Pack& pack = packs_[number];
    std::string why;
    may_.of(number);
    auto files = std::make_shared<PackFiles>();
    if (!pack.texts.empty()) {
        files->open_texts(pack.texts);
    } else if (pack.of_a_feature()) {
        files->open_texts(feature_files(pack.id));
    } else if (!pack.archive) {
        files->open_folder(pack.path);
    } else if (!files->open_archive(pack.path, may_, why)) {
        LOG_ERROR("Failed to open pack %s: %s", pack.path.c_str(), why.c_str());
        in_part_[number] = true;
        return;
    }

    // Its `filter`, ahead of what it holds itself: what of the packs below it is not there any more (PackEntry.filterAll).
    PackFile meta;
    std::string bytes;
    if (Filter filter; files->find("pack.mcmeta", meta)) {
        if (!files->read(meta, may_, bytes, why, PackFiles::kMostMeta) || !read_filter(bytes, may_, filter, why)) {
            LOG_ERROR("Failed to get filter section from pack %s: %s", pack.id.c_str(), why.c_str());
        } else if (!filter.blocks.empty()) {
            std::erase_if(files_, [&](auto& one) {
                if (!filter.blocks_file(one.first.space, one.first.path, may_)) return false;
                // (What a world is made with is in no pack: WorldGenSettings, of its own file.)
                std::erase_if(one.second, [&](const Resource& r) { return packs_[r.pack].texts.empty(); });
                return one.second.empty();
            });
        }
        why.clear();
    }

    // Its overlays' files ahead of its own, the last overlay's ahead of all (OverlayedPackResources: "putIfAbsent").
    std::map<std::string, PackFile> mine;  // by "<namespace>/<path>"
    for (usize i = pack.overlays.size() + 1; i-- > 0 && !may_.over();) {
        const std::string under = i == 0 ? "data/" : pack.overlays[i - 1] + "/data/";
        std::vector<PackFile> listed;
        files->list(under, may_, listed, why);
        if (!why.empty()) LOG_ERROR("%s: %s", pack.id.c_str(), why.c_str()), in_part_[number] = true;
        why.clear();
        for (PackFile& f : listed) {
            // (What a file is in the end: its name twice more, a node of two maps, a stack of one.)
            if (!may_.step(kLaySteps) || !may_.keep(kLaid + 2 * f.path.size())) break;
            mine.try_emplace(f.path.substr(under.size()), std::move(f));
        }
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

std::vector<Pack> Resources::in_part() const {
    std::vector<Pack> out;
    for (usize p = 0; p < packs_.size(); ++p)
        if (in_part_[p]) out.push_back(packs_[p]);
    return out;
}

std::span<const Resources::Resource> Resources::stack(std::string_view space, std::string_view path) const {
    const auto at = files_.find({std::string(path), std::string(space)});
    return at == files_.end() ? std::span<const Resource>() : std::span<const Resource>(at->second);
}

std::string_view Resources::own_text(const Resource& r) const {
    return jar()->text(static_cast<u32>(r.file.at), static_cast<u32>(r.file.packed));
}

bool Resources::leave_out(std::string_view space, std::string_view path) {
    const auto at = files_.find({std::string(path), std::string(space)});
    if (at == files_.end() || at->second.empty() || own(at->second.back())) return false;
    at->second.pop_back();
    return true;
}

bool Resources::leave_out(std::string_view folder) {
    const std::string under = std::string(folder) + "/";
    usize left_out = 0;
    for (auto at = files_.lower_bound(Key{under, {}}); at != files_.end() && at->first.path.starts_with(under); ++at)
        left_out += std::erase_if(at->second, [&](const Resource& r) { return !own(r); });
    return left_out != 0;
}

bool Resources::touched(std::string_view folder) const {
    const u32 kind = jar() ? jar()->kind_of(folder) : OwnPack::kNone;
    usize as_it_was = 0;
    const std::string under = std::string(folder) + "/";
    for (auto at = files_.lower_bound(Key{under, {}}); at != files_.end() && at->first.path.starts_with(under); ++at) {
        if (at->second.size() != 1 || !own(at->second[0])) return true;
        ++as_it_was;
    }
    // (What is not there cannot be missed.)
    return kind != OwnPack::kNone && open_[static_cast<usize>(own_)]->has_of_own(kind) &&
           as_it_was != jar()->kinds()[kind].names.size();
}

}  // namespace server::packs
