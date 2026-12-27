// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/repository.hpp"

#include <algorithm>
#include <filesystem>
#include <utility>

#include "base/log.hpp"
#include "proto/wire.hpp"
#include "server/packs/files.hpp"
#include "server/packs/metadata.hpp"

namespace server::packs {

namespace fs = std::filesystem;
using text::Color;
using text::Text;

namespace {

std::vector<u8> encoded(const Text& text) {
    base::ByteBuf tag;
    text.encode(tag);
    return {tag.data, tag.data + tag.len};
}

// ServerPacksSource: the pack of the program, and those in it that hold a feature by themselves (data/minecraft/datapacks/).
void built_in(std::vector<Pack>& out) {
    Pack& vanilla = out.emplace_back();
    vanilla.id = kVanilla;
    vanilla.source = Pack::kBuiltIn;
    vanilla.description = encoded(Text::translatable("dataPack.vanilla.description"));
    vanilla.features = {std::string(kFeatureFlags[0])};
    for (const std::string_view id : {"minecart_improvements", "redstone_experiments", "trade_rebalance"}) {
        Pack& p = out.emplace_back();
        p.id = id;
        p.source = Pack::kFeature;
        p.description = encoded(Text::translatable("dataPack." + std::string(id) + ".description"));
        p.features = {"minecraft:" + std::string(id)};
    }
}

// DirectoryValidator.validateKnownDirectory: every link in it, at any depth, that is not allowed - "from->to", with commas
// between. False: there is more in it than is looked at, and nobody knows what.
bool forbidden_links(const fs::path& folder, const AllowedLinks& links, Allowance& may, u32 deep, u32& seen, std::string& out) {
    std::error_code ec;
    if (deep == PackFiles::kDeepest) return false;
    fs::directory_iterator it(folder, ec);
    for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        if (++seen > PackFiles::kMostFiles || !may.step(500)) return false;
        std::error_code of_it;
        const fs::file_status what = it->symlink_status(of_it);
        if (of_it) continue;
        if (fs::is_symlink(what)) {
            const std::string target = fs::read_symlink(it->path(), of_it).string();
            if (links.allows(target, may)) continue;
            if (out.size() > 4096) continue;  // (a line of the log is no longer: that there is one is enough)
            if (!out.empty()) out += ", ";
            out += it->path().string() + "->" + target;
        } else if (fs::is_directory(what)) {
            if (!forbidden_links(it->path(), links, may, deep + 1, seen, out)) return false;
        }
    }
    return true;
}

// PackDetector.detectPackResources of one entry of the folder: a folder with a pack.mcmeta, or a .zip - behind a link, too, where
// that is allowed. False: it is neither, or may not be; the log says which.
bool detect(const fs::path& entry, const AllowedLinks& links, Allowance& may, Pack& out) {
    std::error_code ec;
    fs::path target = entry;
    fs::file_status what = fs::symlink_status(entry, ec);
    const auto unread = [&] {
        LOG_WARN("Failed to read properties of '%s', ignoring: %s", entry.string().c_str(), ec.message().c_str());
        return false;
    };
    const auto forbidden = [&](const std::string& which) {
        LOG_WARN("Ignoring potential pack entry: Failed to validate '%s'. Found forbidden symlinks: %s", entry.string().c_str(),
                 which.c_str());
        return false;
    };
    if (ec) return unread();
    if (fs::is_symlink(what)) {
        const fs::path to = fs::read_symlink(entry, ec);
        if (ec) return unread();
        if (!links.allows(to.string(), may)) return forbidden(entry.string() + "->" + to.string());
        // (Vanilla looks for one that is not absolute from where the server was started.)
        target = to.is_absolute() ? to : entry.parent_path() / to;
        what = fs::symlink_status(target, ec);
        if (ec || !fs::exists(what)) return unread();
    }
    if (fs::is_directory(what)) {
        std::string which;
        u32 seen = 0;
        if (!forbidden_links(target, links, may, 0, seen, which)) {
            LOG_WARN("Ignoring potential pack entry: '%s' has more in it than is looked at (%zu files, folders %u deep)",
                     entry.string().c_str(), PackFiles::kMostFiles, PackFiles::kDeepest);
            return false;
        }
        if (!which.empty()) return forbidden(which);
        if (fs::is_regular_file(target / "pack.mcmeta", ec)) {
            out.path = target.string();
            return true;
        }
    } else if (fs::is_regular_file(what) && target.filename().string().ends_with(".zip")) {
        out.path = target.string();
        out.archive = true;
        return true;
    }
    LOG_INFO("Found non-pack entry '%s', ignoring", entry.string().c_str());
    return false;
}

// Pack.readMetaAndCreate
bool read_meta(Pack& pack, Allowance& may) {
    PackFiles files;
    std::string why;
    if (!pack.archive) {
        files.open_folder(pack.path);
    } else if (!files.open_archive(pack.path, may, why)) {
        LOG_ERROR("Failed to open pack %s: %s", pack.path.c_str(), why.c_str());
        LOG_WARN("Missing metadata in pack %s", pack.id.c_str());
        return false;
    }
    PackFile meta;
    if (!files.find("pack.mcmeta", meta)) {
        LOG_WARN("Missing metadata in pack %s", pack.id.c_str());
        return false;
    }
    std::string bytes;
    Metadata said;
    std::vector<std::string> log;
    const bool is_one =
        files.read(meta, may, bytes, why, PackFiles::kMostMeta) ? read_metadata(bytes, said, log) : (log.push_back(why), false);
    for (const std::string& line : log) LOG_WARN("%s: %s", pack.id.c_str(), line.c_str());
    if (!is_one) {
        LOG_WARN(log.empty() ? "Missing metadata in pack %s" : "Failed to read pack %s metadata", pack.id.c_str());
        return false;
    }
    pack.description = std::move(said.description);
    pack.features = std::move(said.features);
    pack.overlays = std::move(said.overlays);
    return true;
}

AllowedLinks allowed_links(const std::string& path) {
    AllowedLinks links;
    std::error_code ec;
    if (path.empty() || !fs::exists(path, ec)) return links;
    PackFiles folder;
    folder.open_folder(fs::path(path).parent_path().empty() ? std::string(".") : fs::path(path).parent_path().string());
    std::string text, why;
    Allowance may;
    if (!folder.read({fs::path(path).filename().string()}, may, text, why, PackFiles::kMostMeta) ||
        !AllowedLinks::parse(text, links, why)) {
        LOG_ERROR("Failed to parse allowed_symlinks.txt, disallowing all symbolic links: %s", why.c_str());
        links = {};
    }
    return links;
}

}  // namespace

// ---------------------------------------------------------------------------- one of them

std::string as_typed(std::string_view name) {
    const bool plain = std::all_of(name.begin(), name.end(), [](char c) {  // StringReader.isAllowedInUnquotedString
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.' ||
               c == '+';
    });
    if (plain) return std::string(name);
    std::string out = "\"";
    for (const char c : name) {
        if (c == '\\' || c == '"') out += '\\';
        out += c;
    }
    return out + '"';
}

Text Pack::link(bool enabled) const {
    static constexpr std::string_view kSources[] = {"pack.source.builtin", "pack.source.feature", "pack.source.world"};
    const Text title = source == kBuiltIn
                           ? Text::translatable("dataPack.vanilla.name")
                           : Text::literal(source == kWorld ? std::string_view(id).substr(5) : std::string_view(id));
    Text shown;
    shown.append(title).append("\n").append(Text::encoded(description));
    return Text::translatable("chat.square_brackets")
        .arg(Text::translatable("pack.nameAndSource")
                 .arg(Text::literal(id))
                 .arg(Text::translatable(kSources[source]))
                 .color(Color::kGray))
        .color(enabled ? Color::kGreen : Color::kRed)
        .insertion(as_typed(id))
        .hover_text(std::move(shown));
}

bool only_own(const std::vector<Pack>& packs) {
    return std::all_of(packs.begin(), packs.end(),
                       [](const Pack& p) { return p.path.empty() && p.texts.empty() && !p.of_a_feature(); });
}

const Pack* Repository::pack(std::string_view id) const {
    const auto at = std::lower_bound(available.begin(), available.end(), id,
                                     [](const Pack& p, std::string_view name) { return p.id < name; });
    return at != available.end() && at->id == id ? &*at : nullptr;
}

bool Repository::on(std::string_view id) const { return std::find(selected.begin(), selected.end(), id) != selected.end(); }

std::vector<Pack> Repository::those(const std::vector<std::string>& ids) const {
    std::vector<Pack> out;
    for (const std::string& id : ids)
        if (const Pack* const p = pack(id)) out.push_back(*p);
    return out;
}

Config Repository::config() const {
    Config out{selected, {}, features};
    for (const Pack& p : available)
        if (!on(p.id)) out.disabled.push_back(p.id);
    return out;
}

// ---------------------------------------------------------------------------- all of them

std::vector<Pack> discover(const Place& place, const std::atomic<bool>* give_up) {
    std::vector<Pack> out;
    built_in(out);
    if (!place.folder.empty()) {
        std::error_code ec;
        if (place.writes) fs::create_directories(place.folder, ec);
        fs::directory_iterator it(place.folder, ec);
        if (ec && (place.writes || ec != std::errc::no_such_file_or_directory))
            LOG_WARN("Failed to list packs in %s: %s", place.folder.c_str(), ec.message().c_str());
        const AllowedLinks links = allowed_links(place.links);
        for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
            Pack pack;
            pack.id = "file/" + it->path().filename().string();
            if (proto::utf16_units(pack.id) < 0) {  // (what is on is written into world.json, which is text)
                LOG_WARN("Ignoring a pack whose name is not UTF-8: %s", it->path().string().c_str());
                continue;
            }
            Allowance may(give_up);
            if (may.over()) break;
            if (detect(it->path(), links, may, pack) && read_meta(pack, may)) out.push_back(std::move(pack));
        }
    }
    std::sort(out.begin(), out.end(), [](const Pack& a, const Pack& b) { return a.id < b.id; });
    return out;
}

void reload(Repository& all, const Place& place, const std::atomic<bool>* give_up) {
    all.available = discover(place, give_up);
    std::erase_if(all.selected, [&](const std::string& id) { return !all.pack(id); });
}

void configure(Repository& all, const Config& kept, bool safe, bool anew) {
    const auto listed = [](const std::vector<std::string>& ids, std::string_view id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    // The features a pack may ask for; and behind the packs, those the world has: what it was made with, and - of one that is
    // being made - what they do ask for.
    std::vector<std::string> allowed;
    all.selected.clear(), all.features.clear();
    if (anew)
        allowed.assign(std::begin(kFeaturesThereAre), std::end(kFeaturesThereAre));
    else
        for (const std::string& flag : kept.features) {
            if (flag == kFeatureFlags[0] || listed(allowed, flag)) continue;
            if (feature_is_here(flag))
                allowed.push_back(flag);
            else
                LOG_WARN("The world was made with the feature %s, which this server does not have: it goes on without",
                         flag.c_str());
        }
    const auto take_features = [&] {
        if (!anew) all.features = allowed;
        for (const Pack& p : all.available) {
            // enableForcedFeaturePacks
            const bool forced = !anew && !all.on(p.id) && p.of_a_feature() && missing_features(p.features, allowed).empty() &&
                                std::none_of(all.available.begin(), all.available.end(), [&](const Pack& other) {
                                    return all.on(other.id) && missing_features(p.features, other.features).empty();
                                });
            if (forced) {
                LOG_INFO("Found feature pack ('%s') for requested feature, forcing to enabled", p.id.c_str());
                all.selected.push_back(p.id);
            }
            if (!all.on(p.id)) continue;
            for (const std::string& flag : p.features)
                if (flag != kFeatureFlags[0] && !listed(all.features, flag)) all.features.push_back(flag);
        }
    };
    if (safe) {
        all.selected.emplace_back(kVanilla);
        return take_features();
    }
    for (const std::string& id : kept.enabled) {
        if (!all.pack(id))
            LOG_WARN("Missing data pack %s", id.c_str());
        else if (!all.on(id))
            all.selected.push_back(id);
    }
    for (const Pack& p : all.available) {
        if (listed(kept.disabled, p.id)) continue;
        const bool is_on = all.on(p.id);
        const std::string missing = missing_features(p.features, allowed);
        if (!is_on && p.source != Pack::kFeature) {  // PackSource.shouldAddAutomatically
            if (missing.empty()) {
                LOG_INFO("Found new data pack %s, loading it automatically", p.id.c_str());
                all.selected.push_back(p.id);
            } else {
                LOG_INFO("Found new data pack %s, but can't load it due to missing features %s", p.id.c_str(), missing.c_str());
            }
        }
        if (is_on && !missing.empty()) {
            LOG_WARN("Pack %s requires features %s that are not enabled for this world, disabling pack.", p.id.c_str(),
                     missing.c_str());
            std::erase(all.selected, p.id);
        }
    }
    // (Vanilla forces its own where none is left. Here it is never off: what it holds is in the program.)
    if (!all.on(kVanilla)) {
        LOG_INFO("The data pack vanilla is part of this server, and is on");
        all.selected.emplace(all.selected.begin(), kVanilla);
    }
    take_features();
}

std::vector<std::string> with_new(const Repository& all, const Config& kept) {
    std::vector<std::string> out = all.selected;
    for (const Pack& p : all.available) {
        // (After a start with --safeMode no pack is known to be off, and vanilla then switches on its experimental ones as well.)
        if (p.source == Pack::kFeature || all.on(p.id)) continue;
        if (std::find(kept.disabled.begin(), kept.disabled.end(), p.id) == kept.disabled.end()) out.push_back(p.id);
    }
    return out;
}

// ---------------------------------------------------------------------------- links

namespace {

// java.nio's globs ("[glob]/srv/packs/*"), as a regular expression: '*' and '?' stay within a folder's name, "**" does not.
// (FileSystem.getPathMatcher is the JDK's: known of it, not read here.)
bool of_glob(std::string_view glob, std::string& out, std::string& why) {
    bool group = false;
    for (usize i = 0; i < glob.size(); ++i) {
        const char c = glob[i];
        switch (c) {
            case '\\':
                if (++i == glob.size()) {
                    why = "No character to escape";
                    return false;
                }
                out += '\\';
                out += glob[i];
                break;
            case '*':
                if (i + 1 < glob.size() && glob[i + 1] == '*')
                    out += ".*", ++i;
                else
                    out += "[^/]*";
                break;
            case '?': out += "[^/]"; break;
            case '[': {
                const usize end = glob.find(']', i + 2);
                if (end == std::string_view::npos) {
                    why = "Missing ']'";
                    return false;
                }
                std::string set(glob.substr(i + 1, end - i - 1));
                if (set.starts_with('!')) set[0] = '^';
                out += "[[^/]&&[" + set + "]]";
                i = end;
                break;
            }
            case '{':
                if (std::exchange(group, true)) {
                    why = "Cannot nest groups";
                    return false;
                }
                out += "(?:(?:";
                break;
            case '}': out += std::exchange(group, false) ? "))" : "}"; break;
            case ',': out += group ? ")|(?:" : ","; break;
            default:
                if (std::string_view(".^$+|()@%").find(c) != std::string_view::npos) out += '\\';
                out += c;
        }
    }
    if (group) why = "Missing '}'";
    return !group;
}

}  // namespace

bool AllowedLinks::parse(std::string_view text, AllowedLinks& out, std::string& why) {
    out = {};
    Allowance may;
    while (!text.empty()) {
        const usize end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.find_first_not_of(" \t") == std::string_view::npos || line.starts_with('#')) continue;
        if (!line.starts_with('[')) {
            out.prefixes_.emplace_back(line);
            continue;
        }
        const usize close = line.find(']', 1);
        if (close == std::string_view::npos) {
            why = "Unterminated type in line '" + std::string(line) + "'";
            return false;
        }
        const std::string_view type = line.substr(1, close - 1), what = line.substr(close + 1);
        if (type == "prefix") {
            out.prefixes_.emplace_back(what);
        } else if (type == "glob" || type == "regex") {
            std::string pattern;
            if (type == "regex")
                pattern = what;
            else if (!of_glob(what, pattern, why))
                return false;
            if (!Pattern::compile(pattern, may, out.patterns_.emplace_back(), why)) return false;
        } else {
            why = "Unsupported definition type in line '" + std::string(line) + "'";
            return false;
        }
    }
    return true;
}

bool AllowedLinks::allows(std::string_view target, Allowance& may) const {
    if (std::any_of(prefixes_.begin(), prefixes_.end(), [&](const std::string& p) { return target.starts_with(p); })) return true;
    return std::any_of(patterns_.begin(), patterns_.end(), [&](const Pattern& p) { return p.matches(target, may); });
}

}  // namespace server::packs
