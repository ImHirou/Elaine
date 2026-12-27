// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/metadata.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>
#include <unordered_set>

#include "nbt/nbt.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "server/packs/json.hpp"
#include "text/component.hpp"
#include "text/text.hpp"

namespace server::packs {

namespace {

// PackFormat.lastPreMinorVersion(SERVER_DATA): up to this one a format was one number, in `pack_format` and `supported_formats`;
// what is for a later one says so in `min_format` and `max_format`.
constexpr i32 kLastWithoutMinor = 81;

// Codec.INT over JsonOps: any number, a fraction toward nought.
bool whole(yyjson_val* v, i32& out) {
    if (!yyjson_is_num(v)) return false;
    out = yyjson_is_real(v)   ? static_cast<i32>(std::clamp(yyjson_get_real(v), -2147483648.0, 2147483647.0))
          : yyjson_is_sint(v) ? static_cast<i32>(yyjson_get_sint(v))
                              : static_cast<i32>(yyjson_get_uint(v));
    return true;
}

// PackFormat.fullCodec: 121, [121] or [121, 3] - of a list that goes on, up to 256, the first two.
bool read_format(yyjson_val* v, i32 minor, Format& out) {
    const auto natural = [](yyjson_val* n, i32& to) { return whole(n, to) && to >= 0; };
    out.minor = minor;
    if (!yyjson_is_arr(v)) return natural(v, out.major);
    const usize count = yyjson_arr_size(v);
    if (count < 1 || count > 256) return false;
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(v, i, n, one) {
        i32 value;
        if (!natural(one, value)) return false;
        if (i == 0) out.major = value;
        if (i == 1) out.minor = value;
    }
    return true;
}

struct Range {
    i32 min = 0, max = 0;
};
// InclusiveRange.codec(Codec.INT): 5, [3, 5] or {min_inclusive: 3, max_inclusive: 5}, the least first.
bool read_range(yyjson_val* v, Range& out) {
    if (yyjson_is_num(v)) return whole(v, out.min) && whole(v, out.max);
    const bool list = yyjson_is_arr(v) && yyjson_arr_size(v) == 2;
    return whole(list ? yyjson_arr_get(v, 0) : member(v, "min_inclusive"), out.min) &&
           whole(list ? yyjson_arr_get(v, 1) : member(v, "max_inclusive"), out.max) && out.min <= out.max;
}

// PackFormat.IntermediaryFormat
struct Said {
    std::optional<Format> min, max;
    std::optional<i32> format;
    std::optional<Range> supported;

    // effectiveMinMajorVersion
    i32 least() const {
        const i32 a = min ? min->major : 2147483647, b = supported ? supported->min : 2147483647;
        return std::min(a, b);
    }
};

// The fields of one, `old` the name of the older range. (optionalFieldOf: one that is there and wrong is a mistake.)
bool read_said(yyjson_val* v, std::string_view old, bool has_pack_format, Said& out, std::string& why) {
    const auto field = [&](std::string_view name, auto& to, auto&& read) {
        yyjson_val* const at = member(v, name);
        if (!at) return true;
        to.emplace();
        if (read(at, *to)) return true;
        why = "what stands in '" + std::string(name) + "' is no format";
        return false;
    };
    return field("min_format", out.min, [](yyjson_val* at, Format& to) { return read_format(at, 0, to); }) &&
           field("max_format", out.max, [](yyjson_val* at, Format& to) { return read_format(at, kAnyMinor, to); }) &&
           (!has_pack_format || field("pack_format", out.format, whole)) && field(old, out.supported, read_range);
}

std::string shown(Format f) { return std::to_string(f.major) + "." + (f.minor == kAnyMinor ? "*" : std::to_string(f.minor)); }

// PackFormat.IntermediaryFormat.validate, in vanilla's words.
struct Validation {
    const Said& said;
    bool has_pack_format, needs_old;
    std::string context;
    std::string_view old;
    std::string& why;

    bool no(std::string what) const {
        why = std::move(what);
        return false;
    }
    bool main_format_within(i32 min, i32 max) const {
        const i32 main = *said.format;
        if (main < min || main > max)
            return no("Pack declared support for versions " + std::to_string(min) + " to " + std::to_string(max) +
                      " but declared main format is " + std::to_string(main));
        if (main < 15)
            return no(
                "Multi-version packs cannot support minimum version of less than 15, since this will leave versions in range "
                "unable "
                "to load pack.");
        return true;
    }
    std::string needs(std::string_view what, std::string_view add) const {
        const std::string last = std::to_string(kLastWithoutMinor);
        return ", but game versions supporting formats 15 to " + last + " require a " + std::string(what) + " field. Add " +
               std::string(add) + " or require a version greater or equal to " + std::to_string(kLastWithoutMinor + 1) + ".0.";
    }
    bool of_new(Formats& out) const {
        const i32 least = said.min->major, most = said.max->major;
        const std::string field(old);
        if (*said.min > *said.max)
            return no(context + " min_format (" + shown(*said.min) + ") is greater than max_format (" + shown(*said.max) + ")");
        if (least > kLastWithoutMinor && !needs_old) {
            if (said.supported)
                return no(context + " key " + field + " is deprecated starting from pack format " +
                          std::to_string(kLastWithoutMinor + 1) + ". Remove " + field + " from your pack.mcmeta.");
            if (has_pack_format && said.format && !main_format_within(least, most)) return false;
        } else {
            if (!said.supported)
                return no(context + " declares support for format " + std::to_string(least) +
                          needs(field,
                                "\"" + field + "\": [" + std::to_string(least) + ", " + std::to_string(kLastWithoutMinor) + "]"));
            if (said.supported->min != least)
                return no(context + " version declaration mismatch between " + field + " (from " +
                          std::to_string(said.supported->min) + ") and min_format (" + shown(*said.min) + ")");
            if (said.supported->max != most && said.supported->max != kLastWithoutMinor)
                return no(context + " version declaration mismatch between " + field + " (up to " +
                          std::to_string(said.supported->max) + ") and max_format (" + shown(*said.max) + ")");
            if (has_pack_format) {
                if (!said.format)
                    return no(context + " declares support for formats up to " + std::to_string(kLastWithoutMinor) +
                              needs("pack_format", "\"pack_format\": " + std::to_string(least)));
                if (!main_format_within(least, most)) return false;
            }
        }
        out = {*said.min, *said.max};
        return true;
    }
    bool of_old(Formats& out) const {
        const auto [least, most] = *said.supported;
        if (most > kLastWithoutMinor)
            return no(context + " declares support for version newer than " + std::to_string(kLastWithoutMinor) +
                      ", but is missing mandatory fields min_format and max_format");
        if (has_pack_format) {
            if (!said.format)
                return no(context + " declares support for formats up to " + std::to_string(kLastWithoutMinor) +
                          needs("pack_format", "\"pack_format\": " + std::to_string(least)));
            if (!main_format_within(least, most)) return false;
        }
        out = {{least, 0}, {most, 0}};
        return true;
    }
    bool operator()(Formats& out) const {
        if (said.min.has_value() != said.max.has_value())
            return no(context + " missing field, must declare both min_format and max_format");
        if (needs_old && !said.supported)
            return no(context + " missing required field " + std::string(old) +
                      ", must be present in all overlays for any overlays to work across game versions");
        if (said.min) return of_new(out);
        if (said.supported) return of_old(out);
        if (has_pack_format && said.format) {
            if (*said.format > kLastWithoutMinor)
                return no(context + " declares support for version newer than " + std::to_string(kLastWithoutMinor) +
                          ", but is missing mandatory fields min_format and max_format");
            out = {{*said.format, 0}, {*said.format, 0}};
            return true;
        }
        return no(context + " could not be parsed, missing format version information");
    }
};

// ComponentSerialization.CODEC.fieldOf("description"), of the `pack` section.
bool read_description(yyjson_val* section, std::vector<u8>& out, std::string& why) {
    yyjson_val* const said = member(section, "description");
    if (!said) {
        why = "No key description";
        return false;
    }
    base::ByteBuf tag, text;
    nbt::Doc doc;
    if (!to_tag(said, tag, why)) return false;
    const text::Result made = doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone
                                  ? text::Result::kInvalid
                                  : text::transcode(doc.root(), text);
    if (made == text::Result::kInvalid) {
        why = "the description is no text component";
        return false;
    }
    if (made == text::Result::kUnsupported) {  // (vanilla reads it: the pack is one)
        text.clear();
        text::Text().encode(text);
    }
    out.assign(text.data, text.data + text.len);
    return true;
}

// OverlayMetadataSection: the folders that this version lays over the pack.
bool read_overlays(yyjson_val* section, std::vector<std::string>& out, std::vector<std::string>& log, std::string& why) {
    yyjson_val* const entries = member(section, "entries");
    if (!yyjson_is_arr(entries)) {
        why = "No key entries";
        return false;
    }
    struct Entry {
        Said said;
        std::string folder;
    };
    std::vector<Entry> all;
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(entries, i, n, one) {
        Entry& e = all.emplace_back();
        if (!read_said(one, "formats", false, e.said, why)) return false;
        yyjson_val* const folder = member(one, "directory");
        e.folder = text_of(folder);
        const bool named = !e.folder.empty() && std::all_of(e.folder.begin(), e.folder.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        });
        // (".." is let through by vanilla's pattern, and is the folder of all packs: it is none here.)
        if (!named || e.folder == "..") {
            why = e.folder + " is not accepted directory name";
            return false;
        }
    }
    i32 least = 2147483647;
    for (const Entry& e : all) least = std::min(least, e.said.least());
    for (const Entry& e : all) {
        if (!e.said.min && !e.said.max && !e.said.supported) {
            log.push_back("Unknown or broken overlay entry " + e.folder);
            continue;
        }
        Formats formats;
        if (!Validation{e.said, false, least <= kLastWithoutMinor, "Overlay \"" + e.folder + "\"", "formats", why}(formats))
            return false;
        if (formats.has(current_format())) out.push_back(e.folder);
    }
    // (One that is named twice lies where it is named last: what is in it has been found by then. Nobody goes through it again.)
    std::unordered_set<std::string_view> seen;
    std::vector<std::string> each;
    for (usize k = out.size(); k-- > 0;)
        if (seen.insert(out[k]).second) each.push_back(out[k]);
    std::reverse(each.begin(), each.end());
    out = std::move(each);
    return true;
}

// FeatureFlagsMetadataSection
bool read_features(yyjson_val* section, std::vector<std::string>& out, std::string& why) {
    yyjson_val* const enabled = member(section, "enabled");
    if (!yyjson_is_arr(enabled)) {
        why = "No key enabled";
        return false;
    }
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(enabled, i, n, one) {
        proto::Identifier id;
        if (!yyjson_is_str(one) || !proto::parse_identifier(text_of(one), id)) {
            why = "a feature is named by an identifier";
            return false;
        }
        std::string name = std::string(id.ns) + ":" + std::string(id.path);
        if (std::find(std::begin(kFeatureFlags), std::end(kFeatureFlags), name) == std::end(kFeatureFlags)) {
            why = "Unknown feature ids: [" + name + "]";
            return false;
        }
        if (std::find(out.begin(), out.end(), name) == out.end()) out.push_back(std::move(name));
    }
    return true;
}

}  // namespace

Format current_format() {
    static const Format kNow = [] {
        const std::string_view said = proto::gen::kDataPackVersion;
        Format f;
        const auto major = std::from_chars(said.data(), said.data() + said.size(), f.major);
        if (major.ptr != said.data() + said.size()) std::from_chars(major.ptr + 1, said.data() + said.size(), f.minor);
        return f;
    }();
    return kNow;
}

bool feature_is_here(std::string_view flag) {
    return flag == kFeatureFlags[0] ||
           std::find(std::begin(kFeaturesThereAre), std::end(kFeaturesThereAre), flag) != std::end(kFeaturesThereAre);
}

std::string missing_features(const std::vector<std::string>& asked, const std::vector<std::string>& has) {
    std::string out;
    for (const std::string_view flag : kFeatureFlags) {
        if (flag == kFeatureFlags[0] || std::find(asked.begin(), asked.end(), flag) == asked.end() ||
            std::find(has.begin(), has.end(), flag) != has.end())
            continue;
        if (!out.empty()) out += ", ";
        out += flag;
    }
    return out;
}

bool Filter::blocks_file(std::string_view space, std::string_view path, Allowance& may) const {
    const auto named = [&](std::string_view what, std::optional<Pattern> Block::* which) {
        return std::any_of(blocks.begin(), blocks.end(),
                           [&](const Block& b) { return !(b.*which) || (b.*which)->find(what, may); });
    };
    return named(space, &Block::space) && named(path, &Block::path);
}

bool read_metadata(std::string_view bytes, Metadata& out, std::vector<std::string>& log) {
    out = {};
    Json json;
    std::string why;
    const bool read = json.parse(bytes, why, true) && (yyjson_is_obj(json.root()) || (why = "it is no object", false));
    if (!read) {
        log.push_back("Error reading pack metadata, attempting fallback type: " + why);
        return false;
    }
    // (ResourceMetadata.getSection: a section that is null is one, and no codec takes it.)
    yyjson_val* const section = section_of(json.root(), "pack");
    if (!section) return false;
    Said said;
    Formats formats;
    if (read_description(section, out.description, why) && read_said(section, "supported_formats", true, said, why) &&
        Validation{said, true, false, "Pack", "supported_formats", why}(formats)) {
        out.formats = formats;
    } else {
        log.push_back("Error reading pack metadata, attempting fallback type: " + why);
        if (out.description.empty() && !read_description(section, out.description, why)) return false;
    }
    if (yyjson_val* const features = section_of(json.root(), "features");
        features && !read_features(features, out.features, why)) {
        log.push_back(why);
        return false;
    }
    if (yyjson_val* const overlays = section_of(json.root(), "overlays");
        overlays && !read_overlays(overlays, out.overlays, log, why)) {
        log.push_back(why);
        return false;
    }
    return true;
}

bool read_filter(std::string_view bytes, Allowance& may, Filter& out, std::string& why) {
    out = {};
    Json json;
    if (!json.parse(bytes, why, true)) return false;
    yyjson_val* const section = section_of(json.root(), "filter");
    if (!section) return true;
    yyjson_val* const block = member(section, "block");
    if (!yyjson_is_arr(block)) {
        why = "No key block";
        return false;
    }
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(block, i, n, one) {
        if (!yyjson_is_obj(one)) {
            why = "what is blocked is an object";
            return false;
        }
        if (!may.keep(sizeof(Filter::Block))) {
            why = may.why();
            return false;
        }
        Filter::Block& b = out.blocks.emplace_back();
        for (const auto& [name, to] : {std::pair{"namespace", &b.space}, std::pair{"path", &b.path}}) {
            yyjson_val* const pattern = member(one, name);
            if (!pattern) continue;
            if (!yyjson_is_str(pattern) || !Pattern::compile(text_of(pattern), may, to->emplace(), why)) {
                why = "Invalid regex pattern '" + std::string(text_of(pattern)) + "': " + why;
                return false;
            }
        }
    }
    return true;
}

// PackMetadataSection.SERVER_TYPE's codec of (description, current.minorRange()), as DataPackCommand.createPack writes it: the
// range is of formats behind the last without a minor one, so there is neither a pack_format nor supported_formats.
std::string new_metadata(const std::vector<u8>& description) {
    nbt::Doc doc;
    doc.parse(description, nbt::Form::kNameless, nbt::kTrusted);
    const Format now = current_format();
    const std::string least =
        now.minor == 0 ? std::to_string(now.major) : "[" + std::to_string(now.major) + "," + std::to_string(now.minor) + "]";
    return indented("{\"pack\":{\"description\":" + component_json(doc.root()) + ",\"min_format\":" + least +
                    ",\"max_format\":" + std::to_string(now.major) + "}}");
}

}  // namespace server::packs
