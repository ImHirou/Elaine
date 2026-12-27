// SPDX-License-Identifier: GPL-3.0-or-later
// pack.mcmeta: what a data pack says of itself (PackMetadataSection, PackFormat, OverlayMetadataSection, ResourceFilterSection,
// FeatureFlagsMetadataSection; Pack.readPackMetadata).
//
// Which formats a pack is for decides nothing on a server: vanilla loads an old one, or one of a later version, like any other,
// and says nothing of it. What they do decide is which of the pack's overlays are laid over it - and a pack whose formats are
// written so that no game could read them is read for its description alone, with no format at all.
#pragma once

#include <compare>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/pattern.hpp"

namespace server::packs {

// PackFormat: "121.0".
struct Format {
    i32 major = 0, minor = 0;
    auto operator<=>(const Format&) const = default;
};
inline constexpr i32 kAnyMinor = 2147483647;
struct Formats {
    Format min, max;  // both of them too
    bool has(Format f) const { return f >= min && f <= max; }
};
// What this version's data packs are: SharedConstants.getCurrentVersion().packVersion(SERVER_DATA), of version.json.
Format current_format();

// ResourceFilterSection: which files of the packs below it are not there. (Whether a namespace is meant and whether a path is are
// asked apart: a namespace that one of its patterns names and a path that another does are both blocked, as in vanilla.)
struct Filter {
    struct Block {
        std::optional<Pattern> space, path;  // none: any
    };
    std::vector<Block> blocks;
    // `path`: from the namespace's folder on, "function/foo.mcfunction".
    bool blocks_file(std::string_view space, std::string_view path, Allowance& may) const;
};

struct Metadata {
    // The description: a text component as text::transcode wrote it (type, payload).
    std::vector<u8> description;
    std::optional<Formats> formats;     // none: they could not be read (FALLBACK_TYPE; PackCompatibility.UNKNOWN)
    std::vector<std::string> features;  // the feature flags it asks for, in full
    std::vector<std::string> overlays;  // the folders laid over it by this version, the first the lowest
};

// The feature flags there are (FeatureFlags.REGISTRY). Every world has the first; the others in the order vanilla names them in:
// a HashSet's of their identifiers (FeatureFlagRegistry.toNames).
inline constexpr std::string_view kFeatureFlags[] = {"minecraft:vanilla", "minecraft:redstone_experiments",
                                                     "minecraft:trade_rebalance", "minecraft:minecart_improvements"};
// ...of which a world here may be made with these. (`trade_rebalance` is nothing but the files of its pack; the other two are
// features of code that nobody has written here.)
inline constexpr std::string_view kFeaturesThereAre[] = {"minecraft:trade_rebalance"};
bool feature_is_here(std::string_view flag);
// FeatureFlags.printMissingFlags, of the flags of a pack that are not among `has` (Config::features); empty: it has all it asks
// for.
std::string missing_features(const std::vector<std::string>& asked, const std::vector<std::string>& has);

// Pack.readPackMetadata, of the bytes of a pack.mcmeta. False: it is no pack. `log`: what vanilla says of it, a line each - for
// one that is a pack as well; nothing of one that is none: it does not say that it is ("Missing metadata in pack").
bool read_metadata(std::string_view bytes, Metadata& out, std::vector<std::string>& log);
// Its `filter`, which is read only as the pack is opened. False: it has one that is wrong ("Failed to get filter section").
bool read_filter(std::string_view bytes, Allowance& may, Filter& out, std::string& why);

// DataPackCommand.createPack: what is written of a pack that is new, `description` as a component's tag.
std::string new_metadata(const std::vector<u8>& description);

}  // namespace server::packs
