// SPDX-License-Identifier: GPL-3.0-or-later
// The argument types that are vanilla's own: coordinates, entity selectors, block states and
// items. Each is the port of its parser in net.minecraft.commands.arguments (26.3) - the same
// steps over the reader, the same error at the same cursor - named at each function. (An item predicate has a file of its own:
// item_predicate.cpp.)
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <functional>
#include <map>

#include "item/codec.hpp"
#include "item/dialog.hpp"
#include "item/slot_range.hpp"
#include "phys/mth.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "proto/static_data.hpp"
#include "proto/wire.hpp"
#include "server/commands/command.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/library.hpp"
#include "server/records/advancements.hpp"
#include "server/save/particle_tags.hpp"
#include "worldgen/names.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace server::cmd {

using text::Text;

namespace {

struct Reader {
    std::string_view s;
    u32 at;
    bool can_read(u32 n = 1) const { return at + n <= s.size(); }
    char peek(u32 ahead = 0) const { return s[at + ahead]; }
    void skip_whitespace() {
        while (can_read() && (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == '\r'))
            ++at;  // Character.isWhitespace
    }
};

Error here(const Reader& r, Text message) { return {std::move(message), static_cast<i32>(r.at)}; }
Error at(u32 cursor, Text message) { return {std::move(message), static_cast<i32>(cursor)}; }
Text tr(std::string_view key) { return Text::translatable(key); }
// Not vanilla's: something its parser reads and this server does not.
Text unsupported(std::string_view what) {
    std::string s(what);
    s += " are not supported by this server yet";
    return Text::literal(s);
}

bool allowed_number(char c) { return (c >= '0' && c <= '9') || c == '.' || c == '-'; }
bool allowed_unquoted(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.' ||
           c == '+';
}
bool plain_decimal(std::string_view t) {
    usize i = t.starts_with('-') ? 1 : 0;
    usize digits = 0, points = 0;
    for (; i < t.size(); ++i) {
        if (t[i] == '.')
            ++points;
        else if (t[i] >= '0' && t[i] <= '9')
            ++digits;
        else
            return false;
    }
    return digits > 0 && points <= 1;
}
double to_double(std::string_view t) {
    const std::string z(t);
    return std::strtod(z.c_str(), nullptr);
}

// StringReader.readDouble / readInt (as in command.cpp; the errors are Brigadier's).
bool read_double(Reader& r, double& out, Error& err) {
    const u32 start = r.at;
    while (r.can_read() && allowed_number(r.peek())) ++r.at;
    const std::string_view t = r.s.substr(start, r.at - start);
    if (t.empty()) {
        err = here(r, tr("parsing.double.expected"));
        return false;
    }
    if (!plain_decimal(t)) {
        r.at = start;
        err = here(r, tr("parsing.double.invalid").arg(t));
        return false;
    }
    out = to_double(t);
    return true;
}
bool read_int(Reader& r, i32& out, Error& err) {
    const u32 start = r.at;
    while (r.can_read() && allowed_number(r.peek())) ++r.at;
    const std::string_view t = r.s.substr(start, r.at - start);
    if (t.empty()) {
        err = here(r, tr("parsing.int.expected"));
        return false;
    }
    const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), out);
    if (ec != std::errc() || end != t.data() + t.size()) {
        r.at = start;
        err = here(r, tr("parsing.int.invalid").arg(t));
        return false;
    }
    return true;
}
std::string_view read_unquoted(Reader& r) {
    const u32 start = r.at;
    while (r.can_read() && allowed_unquoted(r.peek())) ++r.at;
    return r.s.substr(start, r.at - start);
}
bool read_string(Reader& r, std::string& out, Error& err) {  // StringReader.readString
    out.clear();
    if (!r.can_read()) return true;
    const char quote = r.peek();
    if (quote != '"' && quote != '\'') {
        out = read_unquoted(r);
        return true;
    }
    ++r.at;
    bool escaped = false;
    while (r.can_read()) {
        const char c = r.s[r.at++];
        if (escaped) {
            if (c != quote && c != '\\') {
                --r.at;
                err = here(r, tr("parsing.quote.escape").arg(std::string_view(&c, 1)));
                return false;
            }
            out += c;
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == quote) {
            return true;
        } else {
            out += c;
        }
    }
    err = here(r, tr("parsing.quote.expected.end"));
    return false;
}
bool read_identifier(Reader& r, std::string& out, Error& err) {  // Identifier.read
    const u32 start = r.at;
    const auto allowed = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c == '/' || c == '.' || c == '-';
    };
    while (r.can_read() && allowed(r.peek())) ++r.at;
    proto::Identifier id;
    if (!proto::parse_identifier(r.s.substr(start, r.at - start), id)) {
        r.at = start;
        err = here(r, tr("argument.id.invalid"));
        return false;
    }
    out.assign(id.ns);
    out += ':';
    out += id.path;
    return true;
}

// ---------------------------------------------------------------------------- coordinates

// WorldCoordinate.parseDouble
bool world_double(Reader& r, bool center, Coordinate& out, Error& err) {
    if (r.can_read() && r.peek() == '^') {
        err = here(r, tr("argument.pos.mixed"));
        return false;
    }
    if (!r.can_read()) {
        err = here(r, tr("argument.pos.missing.double"));
        return false;
    }
    out.relative = r.peek() == '~';
    if (out.relative) ++r.at;
    const u32 start = r.at;
    out.value = 0;
    if (r.can_read() && r.peek() != ' ' && !read_double(r, out.value, err)) return false;
    const std::string_view number = r.s.substr(start, r.at - start);
    // A whole number names a block: its middle is meant.
    if (!out.relative && center && number.find('.') == std::string_view::npos) out.value += 0.5;
    return true;
}
// WorldCoordinate.parseInt
bool world_int(Reader& r, Coordinate& out, Error& err) {
    if (r.can_read() && r.peek() == '^') {
        err = here(r, tr("argument.pos.mixed"));
        return false;
    }
    if (!r.can_read()) {
        err = here(r, tr("argument.pos.missing.int"));
        return false;
    }
    out.relative = r.peek() == '~';
    if (out.relative) ++r.at;
    out.value = 0;
    if (!r.can_read() || r.peek() == ' ') return true;
    if (out.relative) return read_double(r, out.value, err);
    i32 whole = 0;
    if (!read_int(r, whole, err)) return false;
    out.value = whole;
    return true;
}
// LocalCoordinates.readDouble
bool local_double(Reader& r, u32 start, Coordinate& out, Error& err) {
    if (!r.can_read()) {
        err = here(r, tr("argument.pos.missing.double"));
        return false;
    }
    if (r.peek() != '^') {
        r.at = start;
        err = here(r, tr("argument.pos.mixed"));
        return false;
    }
    ++r.at;
    out.relative = true;
    out.value = 0;
    return !r.can_read() || r.peek() == ' ' || read_double(r, out.value, err);
}

}  // namespace

void local_position(const double (&from)[3], float yaw, float pitch, const Coordinates& c, double out[3]) {
    constexpr float kRad = 0.017453292f;
    const auto cos = [](float v) { return phys::mth_cos(static_cast<double>(v)); };
    const auto sin = [](float v) { return phys::mth_sin(static_cast<double>(v)); };
    const float y_cos = cos((yaw + 90.0f) * kRad), y_sin = sin((yaw + 90.0f) * kRad);
    const float x_cos = cos(-pitch * kRad), x_sin = sin(-pitch * kRad);
    const float up_cos = cos((-pitch + 90.0f) * kRad), up_sin = sin((-pitch + 90.0f) * kRad);
    const double f[3] = {static_cast<double>(y_cos * x_cos), static_cast<double>(x_sin), static_cast<double>(y_sin * x_cos)};
    const double u[3] = {static_cast<double>(y_cos * up_cos), static_cast<double>(up_sin), static_cast<double>(y_sin * up_cos)};
    const double l[3] = {-(f[1] * u[2] - f[2] * u[1]), -(f[2] * u[0] - f[0] * u[2]), -(f[0] * u[1] - f[1] * u[0])};
    const double left = c.c[0].value, up = c.c[1].value, forwards = c.c[2].value;
    for (u32 a = 0; a < 3; ++a) out[a] = from[a] + (f[a] * forwards + u[a] * up + l[a] * left);
}

// BlockPosArgument.parse, Vec3Argument.parse, Vec2Argument.parse, RotationArgument.parse
bool parse_coordinates(std::string_view line, u32& cursor, Type type, Coordinates& out, Error& err) {
    Reader r{line, cursor};
    const u32 start = r.at;
    const bool two = type == Type::kRotation || type == Type::kVec2 || type == Type::kColumnPos;
    const u32 parts = two ? 2 : 3;
    const std::string_view incomplete = type == Type::kRotation ? "argument.rotation.incomplete"
                                        : two                   ? "argument.pos2d.incomplete"
                                                                : "argument.pos3d.incomplete";
    out.local = !two && r.can_read() && r.peek() == '^';
    if (two && !r.can_read()) {
        err = here(r, tr(incomplete));
        return false;
    }
    for (u32 i = 0; i < parts; ++i) {
        if (i > 0) {  // "x y z": each but the last is followed by a space
            if (!r.can_read() || r.peek() != ' ') {
                r.at = start;
                err = here(r, tr(incomplete));
                return false;
            }
            ++r.at;
        }
        const bool ok = out.local                                             ? local_double(r, start, out.c[i], err)
                        : type == Type::kBlockPos || type == Type::kColumnPos ? world_int(r, out.c[i], err)
                        : type == Type::kRotation ? world_double(r, false, out.c[i], err)
                                                  // x and z are centred, y is not - and of a vec3(false) none is
                                                  : world_double(r, type != Type::kVec3Exact && (i != 1 || two), out.c[i], err);
        if (!ok) return false;
    }
    if (type == Type::kVec2 || type == Type::kColumnPos) {  // "new WorldCoordinates(x, new WorldCoordinate(true, 0.0), z)"
        out.c[2] = out.c[1];
        out.c[1].relative = true, out.c[1].value = 0.0;
    }
    cursor = r.at;
    return true;
}

// ---------------------------------------------------------------------------- tags

namespace {

struct TagTable {
    struct Tag {
        std::string registry, name;
        std::vector<u16> ids;
    };
    std::vector<Tag> tags;
    TagTable() {
        const std::span<const u8> body = proto::tags_body();
        proto::Reader r(body.data(), body.size());
        r.varint();  // the packet id
        const u32 registries = r.varint();
        for (u32 i = 0; i < registries && r.ok; ++i) {
            const std::string_view registry = r.str(32767);
            const u32 count = r.varint();
            for (u32 t = 0; t < count && r.ok; ++t) {
                Tag tag{std::string(registry), std::string(r.str(32767)), {}};
                const u32 n = r.varint();
                for (u32 k = 0; k < n && r.ok; ++k) tag.ids.push_back(static_cast<u16>(r.varint()));
                tags.push_back(std::move(tag));
            }
        }
        if (!r.done()) std::abort();  // generated data is corrupt
    }
};

}  // namespace

namespace {

const TagTable& tag_table() {
    static const TagTable table;
    return table;
}

}  // namespace

bool tag_members(std::string_view registry, std::string_view tag, std::vector<u16>& out) {
    for (const TagTable::Tag& t : tag_table().tags) {
        if (t.registry != registry || t.name != tag) continue;
        out = t.ids;
        return true;
    }
    return false;
}

void each_tag(std::string_view registry, const std::function<void(std::string_view)>& fn) {
    for (const TagTable::Tag& t : tag_table().tags)
        if (t.registry == registry) fn(t.name);
}

// ---------------------------------------------------------------------------- entity selectors

namespace {

// MinMaxBounds.Bounds.fromReader: "1", "1..2", "..2", "1.."
bool read_range(Reader& r, bool integers, bool may_swap, Range& out, Error& err) {
    if (!r.can_read()) {
        err = here(r, tr("argument.range.empty"));
        return false;
    }
    const u32 start = r.at;
    const std::string_view invalid = integers ? "parsing.int.invalid" : "parsing.double.invalid";
    const auto number = [&](double& value, bool& present) {  // readNumber
        const u32 from = r.at;
        // isAllowedInputChar: a digit, a minus, or a point that does not begin "..".
        while (r.can_read()) {
            const char c = r.peek();
            const bool ok = (c >= '0' && c <= '9') || c == '-' || (c == '.' && !(r.can_read(2) && r.peek(1) == '.'));
            if (!ok) break;
            ++r.at;
        }
        const std::string_view t = r.s.substr(from, r.at - from);
        present = !t.empty();
        if (!present) return true;
        i32 whole = 0;
        const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), whole);
        if (integers ? (ec != std::errc() || end != t.data() + t.size()) : !plain_decimal(t)) {
            err = at(start, tr(invalid).arg(t));  // rethrown at the range's start
            return false;
        }
        value = integers ? whole : to_double(t);
        return true;
    };
    if (!number(out.min, out.has_min)) return false;
    if (r.can_read(2) && r.peek() == '.' && r.peek(1) == '.') {
        r.at += 2;
        if (!number(out.max, out.has_max)) return false;
    } else {
        out.max = out.min;
        out.has_max = out.has_min;
    }
    if (!out.has_min && !out.has_max) {
        err = at(start, tr("argument.range.empty"));
        return false;
    }
    if (!may_swap && out.has_min && out.has_max && out.min > out.max) {
        err = at(start, tr("argument.range.swapped"));
        return false;
    }
    return true;
}

// UUID.fromString: five groups of hex digits; each is read as a number and cut to its width.
bool parse_uuid(std::string_view s, Uuid& out) {
    u64 part[5];
    u32 n = 0;
    while (true) {
        const usize dash = s.find('-');
        const std::string_view group = s.substr(0, dash);
        if (n == 5 || group.empty() || group.size() > 16) return false;
        const auto [end, ec] = std::from_chars(group.data(), group.data() + group.size(), part[n], 16);
        if (ec != std::errc() || end != group.data() + group.size()) return false;
        ++n;
        if (dash == std::string_view::npos) break;
        s = s.substr(dash + 1);
    }
    if (n != 5) return false;
    out.hi = (part[0] & 0xFFFFFFFFull) << 32 | (part[1] & 0xFFFFull) << 16 | (part[2] & 0xFFFFull);
    out.lo = (part[3] & 0xFFFFull) << 48 | (part[4] & 0xFFFFFFFFFFFFull);
    return true;
}

// InvertableSetOptionState: an option that may be given once, or any number of times negated.
struct Invertable {
    enum : u8 { kNone, kSingle, kMultiple } state = kNone;
    std::vector<std::string> tags;
    bool can_parse_any() const { return state != kSingle; }
    bool can_parse(bool inverted) const { return inverted ? state != kSingle : state == kNone; }
    void mark(bool inverted) { state = inverted ? kMultiple : kSingle; }
};

struct SelectorParser {
    Reader& r;
    Selector& sel;
    Invertable name, gamemode, team, type;
    bool limited = false, sorted = false, scored = false, advancements = false;
    // EntitySelectorParser.suggestions: what could stand where the reader stopped.
    enum Suggests : u8 {
        kNothing,
        kNameOrSelector,
        kName,
        kSelector,
        kOpenOptions,
        kOptionsKey,
        kNextOrClose,
        kSortValue,
        kGamemodeValue,
        kTypeValue
    } suggests = kNameOrSelector;

    // EntitySelectorParser.shouldInvertValue / isTag
    bool eat(char c) {
        r.skip_whitespace();
        if (!r.can_read() || r.peek() != c) return false;
        ++r.at;
        r.skip_whitespace();
        return true;
    }

    bool usable(std::string_view key) const;
    bool option(std::string_view key, u32 key_start, Error& err);
    bool options(Error& err);
    bool selector(Error& err);
    bool name_or_uuid(Error& err);
};

constexpr std::string_view kGameModes[] = {"survival", "creative", "adventure", "spectator"};  // GameType, by id
constexpr std::string_view kOptions[] = {
    "name",  "distance", "level",    "x",    "y",    "z",   "dx",  "dy",     "dz",           "x_rotation", "y_rotation",
    "limit", "sort",     "gamemode", "team", "type", "tag", "nbt", "scores", "advancements", "predicate"};

// EntitySelectorOptions.Option.canUse: whether the option may come (again).
bool SelectorParser::usable(std::string_view key) const {
    static constexpr std::string_view kAxes[] = {"x", "y", "z", "dx", "dy", "dz"};
    const u32 axis = static_cast<u32>(std::find(std::begin(kAxes), std::end(kAxes), key) - std::begin(kAxes));
    return axis < 3              ? !sel.has_pos[axis]
           : axis < 6            ? !sel.has_delta[axis - 3]
           : key == "name"       ? name.can_parse_any()
           : key == "distance"   ? !sel.has_distance
           : key == "level"      ? !sel.has_level
           : key == "x_rotation" ? !sel.has_rot_x
           : key == "y_rotation" ? !sel.has_rot_y
           : key == "limit"      ? !sel.current_entity && !limited
           : key == "sort"       ? !sel.current_entity && !sorted
           : key == "gamemode"   ? gamemode.can_parse_any()
           : key == "team"       ? team.can_parse_any()
           : key == "type"       ? type.can_parse_any()
           : key == "scores"     ? !scored
                                 : key != "advancements" || !advancements;
}

// EntitySelectorOptions.get, then the option's handler.
bool SelectorParser::option(std::string_view key, u32 key_start, Error& err) {
    const auto inapplicable = [&](u32 start, std::string_view what = {}) {
        err = at(start, tr("argument.entity.options.inapplicable").arg(what.empty() ? key : what));
        return false;
    };
    static constexpr std::string_view kAxes[] = {"x", "y", "z", "dx", "dy", "dz"};
    const u32 axis = static_cast<u32>(std::find(std::begin(kAxes), std::end(kAxes), key) - std::begin(kAxes));
    bool* const axis_set = axis < 3 ? &sel.has_pos[axis] : axis < 6 ? &sel.has_delta[axis - 3] : nullptr;
    if (std::find(std::begin(kOptions), std::end(kOptions), key) == std::end(kOptions)) {
        err = at(key_start, tr("argument.entity.options.unknown").arg(key));
        return false;
    }
    // Whether the option may come (again) is decided before its '=' is asked for.
    if (!usable(key)) return inapplicable(key_start);
    // parseOptions: the key, then '='.
    r.skip_whitespace();
    if (!r.can_read() || r.peek() != '=') {
        err = at(key_start, tr("argument.entity.options.valueless").arg(key));
        return false;
    }
    ++r.at;
    r.skip_whitespace();
    suggests = key == "sort" ? kSortValue : key == "gamemode" ? kGamemodeValue : key == "type" ? kTypeValue : kNothing;

    const u32 start = r.at;
    if (axis_set) {
        sel.world_limited = true;
        *axis_set = true;
        return read_double(r, axis < 3 ? sel.pos[axis] : sel.delta[axis - 3], err);
    }
    if (key == "name") {
        const bool inverted = eat('!');
        std::string value;
        if (!read_string(r, value, err)) return false;
        if (!name.can_parse(inverted)) return inapplicable(start);
        name.mark(inverted);
        sel.tests.push_back({Selector::Test::kName, inverted, 0, std::move(value), {}, {}});
    } else if (key == "distance" || key == "level") {
        const bool level = key == "level";
        Range& range = level ? sel.level : sel.distance;
        if (!read_range(r, level, false, range, err)) return false;
        if ((range.has_min && range.min < 0) || (range.has_max && range.max < 0)) {
            err = at(start, tr(level ? "argument.entity.options.level.negative" : "argument.entity.options.distance.negative"));
            return false;
        }
        (level ? sel.has_level : sel.has_distance) = true;
        if (level)
            sel.includes_entities = false;
        else
            sel.world_limited = true;
    } else if (key == "x_rotation" || key == "y_rotation") {
        const bool x = key == "x_rotation";
        if (!read_range(r, false, true, x ? sel.rot_x : sel.rot_y, err)) return false;
        (x ? sel.has_rot_x : sel.has_rot_y) = true;
    } else if (key == "limit") {
        i32 count = 0;
        if (!read_int(r, count, err)) return false;
        if (count < 1) {
            err = at(start, tr("argument.entity.options.limit.toosmall"));
            return false;
        }
        sel.max_results = count;
        limited = true;
    } else if (key == "sort") {
        const std::string_view how = read_unquoted(r);
        if (how == "nearest")
            sel.order = Selector::kNearest;
        else if (how == "furthest")
            sel.order = Selector::kFurthest;
        else if (how == "random")
            sel.order = Selector::kRandom;
        else if (how == "arbitrary")
            sel.order = Selector::kArbitrary;
        else {
            err = at(start, tr("argument.entity.options.sort.irreversible").arg(how));
            return false;
        }
        sorted = true;
    } else if (key == "gamemode") {
        const bool inverted = eat('!');
        if (!gamemode.can_parse(inverted)) return inapplicable(start);
        const std::string_view mode = read_unquoted(r);
        const auto found = std::find(std::begin(kGameModes), std::end(kGameModes), mode);
        if (found == std::end(kGameModes)) {
            err = at(start, tr("argument.entity.options.mode.invalid").arg(mode));
            return false;
        }
        sel.includes_entities = false;
        sel.tests.push_back({Selector::Test::kGamemode, inverted, static_cast<u32>(found - std::begin(kGameModes)), {}, {}, {}});
        gamemode.mark(inverted);
    } else if (key == "team") {
        const bool inverted = eat('!');
        const std::string_view value = read_unquoted(r);
        if (!team.can_parse(inverted)) return inapplicable(start);
        sel.tests.push_back({Selector::Test::kTeam, inverted, 0, std::string(value), {}, {}});
        team.mark(inverted);
    } else if (key == "type") {
        const bool inverted = eat('!');
        std::string id;
        if (eat('#')) {
            if (type.state == Invertable::kSingle) return inapplicable(start);
            if (!read_identifier(r, id, err)) return false;
            if (std::find(type.tags.begin(), type.tags.end(), id) != type.tags.end()) return inapplicable(start);
            Selector::Test test{Selector::Test::kTypeTag, inverted, 0, {}, {}, {}};
            tag_members("minecraft:entity_type", id, test.ids);  // a tag nobody defined has no members
            sel.tests.push_back(std::move(test));
            type.state = Invertable::kMultiple;
            type.tags.push_back(std::move(id));
        } else {
            if (!type.can_parse(inverted)) return inapplicable(start);
            if (!read_identifier(r, id, err)) return false;
            const u32 found = world::find_entity_type(id);
            if (found == world::kNoId) {
                err = at(start, tr("argument.entity.options.type.invalid").arg(id));
                return false;
            }
            if (found == proto::gen::entity_type::kPlayer && !inverted) sel.includes_entities = false;
            sel.tests.push_back({Selector::Test::kType, inverted, found, {}, {}, {}});
            if (!inverted) sel.type = found;
            type.mark(inverted);
        }
    } else if (key == "tag") {
        const bool inverted = eat('!');
        sel.tests.push_back({Selector::Test::kTag, inverted, 0, std::string(read_unquoted(r)), {}, {}});
    } else if (key == "nbt") {
        const bool inverted = eat('!');
        Selector::Test test{Selector::Test::kNbt, inverted, 0, {}, {}, {}};
        if (!parse_nbt(r.s, r.at, true, test.nbt, err)) return false;
        sel.tests.push_back(std::move(test));
    } else if (key == "scores") {          // {foo=10,bar=1..5}
        const auto expect = [&](char c) {  // StringReader.expect
            if (r.can_read() && r.peek() == c) return ++r.at, true;
            err = here(r, tr("parsing.expected").arg(std::string_view(&c, 1)));
            return false;
        };
        if (!expect('{')) return false;
        r.skip_whitespace();
        while (r.can_read() && r.peek() != '}') {
            r.skip_whitespace();
            const std::string objective(read_unquoted(r));
            r.skip_whitespace();
            if (!expect('=')) return false;
            r.skip_whitespace();
            Range range;
            if (!read_range(r, true, false, range, err)) return false;
            // ("expected.put(name, value)": of an objective that is named twice the later range)
            std::erase_if(sel.scores, [&](const auto& s) { return s.first == objective; });
            sel.scores.emplace_back(objective, range);
            r.skip_whitespace();
            if (r.can_read() && r.peek() == ',') ++r.at;
        }
        if (!expect('}')) return false;
        scored = true;
    } else if (key == "advancements") {
        // {<advancement>=<bool>, <advancement>={<criterion>=<bool>, ...}, ...}: a map of each, so of what is named twice the last
        // word holds; and the commas may be left out ("if (reader.canRead() && reader.peek() == ',') reader.skip()").
        struct Expected {
            bool done = false, by_criteria = false;
            std::map<std::string, bool> criteria;
        };
        std::map<std::string, Expected> expected;
        const auto expect = [&](char c) {  // StringReader.expect
            if (!r.can_read() || r.peek() != c) {
                err = here(r, tr("parsing.expected").arg(std::string_view(&c, 1)));
                return false;
            }
            ++r.at;
            return true;
        };
        const auto boolean = [&](bool& value) {  // StringReader.readBoolean: a word or a quoted one
            const u32 from = r.at;
            std::string word;
            if (!read_string(r, word, err)) return false;
            if (word != "true" && word != "false") {
                if (!word.empty()) r.at = from;
                err = here(r, word.empty() ? tr("parsing.bool.expected") : tr("parsing.bool.invalid").arg(word));
                return false;
            }
            value = word == "true";
            return true;
        };
        const auto equals = [&] {
            r.skip_whitespace();
            if (!expect('=')) return false;
            r.skip_whitespace();
            return true;
        };
        const auto comma = [&] {
            r.skip_whitespace();
            if (r.can_read() && r.peek() == ',') ++r.at;
        };
        const auto more = [&] { return r.can_read() && r.peek() != '}'; };
        if (!expect('{')) return false;
        r.skip_whitespace();
        while (more()) {
            r.skip_whitespace();
            std::string name_of;
            if (!read_identifier(r, name_of, err) || !equals()) return false;
            Expected& one = expected[name_of] = {};
            if (r.can_read() && r.peek() == '{') {
                one.by_criteria = true;
                ++r.at;
                r.skip_whitespace();
                while (more()) {
                    r.skip_whitespace();
                    const std::string criterion(read_unquoted(r));
                    if (!equals() || !boolean(one.criteria[criterion])) return false;
                    comma();
                }
                r.skip_whitespace();
                if (!expect('}')) return false;
            } else if (!boolean(one.done)) {
                return false;
            }
            comma();
        }
        if (!expect('}')) return false;
        advancements = true;
        if (expected.empty()) return true;
        Selector::Test test{Selector::Test::kAdvancements, false, 0, {}, {}, {}};
        for (const auto& [name_of, one] : expected) {
            const u32 number = advancement::find(name_of);
            if (!one.by_criteria || number == advancement::kNone) {
                test.progress.push_back({number, false, one.done});
                continue;
            }
            for (const auto& [criterion, met] : one.criteria)
                test.progress.push_back({advancement::criterion(number, criterion), true, met});
        }
        sel.tests.push_back(std::move(test));
        sel.includes_entities = false;
    } else {  // predicate: "ALWAYS_AVAILABLE", looked up when it is asked (Game::Tables::selects)
        const bool inverted = eat('!');
        Selector::Test test{Selector::Test::kPredicate, inverted, 0, {}, {}, {}};
        if (!read_identifier(r, test.text, err)) return false;
        sel.tests.push_back(std::move(test));
    }
    return true;
}

// EntitySelectorParser.parseOptions: after the '['
bool SelectorParser::options(Error& err) {
    suggests = kOptionsKey;
    r.skip_whitespace();
    while (r.can_read() && r.peek() != ']') {
        r.skip_whitespace();
        const u32 start = r.at;
        std::string key;
        if (!read_string(r, key, err)) return false;
        if (!option(key, start, err)) return false;
        r.skip_whitespace();
        suggests = kNextOrClose;
        if (!r.can_read()) continue;
        if (r.peek() == ',') {
            ++r.at;
            suggests = kOptionsKey;
        } else if (r.peek() != ']') {
            err = here(r, tr("argument.entity.options.unterminated"));
            return false;
        }
    }
    if (!r.can_read()) {
        err = here(r, tr("argument.entity.options.unterminated"));
        return false;
    }
    ++r.at;
    suggests = kNothing;
    return true;
}

// EntitySelectorParser.parseSelector: after the '@'
bool SelectorParser::selector(Error& err) {
    sel.uses_selector = true;
    suggests = kSelector;
    if (!r.can_read()) {
        err = here(r, tr("argument.entity.selector.missing"));
        err.kind = Error::kNoSelectorType;
        return false;
    }
    const u32 start = r.at;
    const char kind = r.s[r.at++];
    const auto players = [&](i32 max, Selector::Order order) {
        sel.max_results = max;
        sel.includes_entities = false;
        sel.order = order;
        sel.type = proto::gen::entity_type::kPlayer;
    };
    const auto entities = [&](i32 max, Selector::Order order) {
        sel.max_results = max;
        sel.includes_entities = true;
        sel.order = order;
        sel.tests.push_back({Selector::Test::kAlive, false, 0, {}, {}, {}});
    };
    switch (kind) {
        case 'p': players(1, Selector::kNearest); break;
        case 'a': players(0x7FFFFFFF, Selector::kArbitrary); break;
        case 'r': players(1, Selector::kRandom); break;
        case 's':
            sel.max_results = 1;
            sel.includes_entities = true;
            sel.current_entity = true;
            break;
        case 'e': entities(0x7FFFFFFF, Selector::kArbitrary); break;
        case 'n': entities(1, Selector::kNearest); break;
        default: {
            r.at = start;
            std::string shown("@");
            shown += kind;
            err = here(r, tr("argument.entity.selector.unknown").arg(shown));
            err.kind = Error::kNoSelectorType;
            return false;
        }
    }
    suggests = kOpenOptions;
    if (r.can_read() && r.peek() == '[') {
        ++r.at;
        return options(err);
    }
    return true;
}

// EntitySelectorParser.parseNameOrUUID
bool SelectorParser::name_or_uuid(Error& err) {
    if (r.can_read()) suggests = kName;
    const u32 start = r.at;
    std::string word;
    if (!read_string(r, word, err)) return false;
    if (parse_uuid(word, sel.uuid)) {
        sel.by_uuid = true;
        sel.includes_entities = true;
    } else {
        if (word.empty() || word.size() > 16) {
            r.at = start;
            err = here(r, tr("argument.entity.invalid"));
            return false;
        }
        sel.by_name = true;
        sel.name = std::move(word);
        sel.includes_entities = false;
    }
    sel.max_results = 1;
    return true;
}

}  // namespace

// EntityArgument.parse (and GameProfileArgument.parse for Type::kProfile)
bool parse_selector(std::string_view line, u32& cursor, Type type, bool allow_selectors, Selector& out, Error& err) {
    Reader r{line, cursor};
    out = {};
    SelectorParser parser{r, out, {}, {}, {}, {}};
    const bool at_sign = r.can_read() && r.peek() == '@';
    if (at_sign) {
        if (!allow_selectors) {
            err = here(r, tr("argument.entity.selector.not_allowed"));
            return false;
        }
        ++r.at;
        if (!parser.selector(err)) return false;
    } else if (type == Type::kProfile) {  // a name, whatever it is made of, up to the next space
        const u32 start = r.at;
        while (r.can_read() && r.peek() != ' ') ++r.at;
        out.by_name = true;
        out.name = line.substr(start, r.at - start);
        out.max_results = 1;
    } else if (!parser.name_or_uuid(err)) {
        return false;
    }
    const bool single = type == Type::kEntity || type == Type::kPlayer;
    const bool players_only = type == Type::kPlayer || type == Type::kPlayers;
    if (type == Type::kProfile) {
        if (at_sign && out.includes_entities) {
            err = here(r, tr("argument.player.entities"));
            return false;
        }
    } else if (out.max_results > 1 && single) {
        // (The cursor goes back to the start of the line, not of the argument: vanilla's own.)
        err = at(0, tr(players_only ? "argument.player.toomany" : "argument.entity.toomany"));
        return false;
    } else if (out.includes_entities && players_only && !out.current_entity) {
        err = at(0, tr("argument.player.entities"));
        return false;
    }
    cursor = r.at;
    return true;
}

// ScoreHolderArgument.parse: a selector, or anything at all up to the next space - "*", which stands for everybody who has a
// score; what begins with a '#', which is nobody's name; a UUID, which is an entity's wherever there is one of it; a name.
bool parse_score_holder(std::string_view line, u32& cursor, bool multiple, bool allow_selectors, std::string& text, Selector& out,
                        Error& err) {
    if (cursor < line.size() && line[cursor] == '@') {
        if (!parse_selector(line, cursor, Type::kEntities, allow_selectors, out, err)) return false;
        if (!multiple && out.max_results > 1) {
            err = at(cursor, tr("argument.entity.toomany"));  // (behind the selector: nothing puts the cursor back)
            return false;
        }
        text = "@";
        return true;
    }
    out = {};
    const usize end = std::min(line.find(' ', cursor), line.size());
    text.assign(line.substr(cursor, end - cursor));
    cursor = static_cast<u32>(end);
    if (text == "*" || text.starts_with('#')) return true;
    out.max_results = 1;
    if (parse_uuid(text, out.uuid)) {
        out.by_uuid = true;
        out.includes_entities = true;
    } else {
        out.by_name = true;
        out.name = text;
    }
    return true;
}

// EntitySelectorParser.fillSuggestions, behind what stands at line[from]: what could come where its reader stops.
void suggest_selector(std::string_view line, u32 from, bool allow_selectors, const std::function<void(u32)>& names,
                      const std::function<void(u32, std::string_view, std::string_view)>& offer) {
    using P = SelectorParser;
    Reader r{line, from};
    Selector sel;
    SelectorParser parser{r, sel, {}, {}, {}, {}};
    Error err;
    bool ok = false;
    if (!r.can_read() || r.peek() != '@') {
        ok = parser.name_or_uuid(err);
    } else if (allow_selectors) {
        ++r.at;
        ok = parser.selector(err);
    } else {
        err.cursor = static_cast<i32>(r.at);
    }
    const u32 at = !ok && err.cursor >= 0 ? static_cast<u32>(err.cursor) : r.at;  // (where the reader was as it threw)
    const auto lower = [](std::string_view s) {
        std::string out(s);
        for (char& c : out)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        return out;
    };
    const std::string typed = lower(line.substr(at));
    const auto selectors = [&](u32 where) {  // fillSelectorSuggestions
        offer(where, "@p", "argument.entity.selector.nearestPlayer");
        offer(where, "@a", "argument.entity.selector.allPlayers");
        offer(where, "@r", "argument.entity.selector.randomPlayer");
        offer(where, "@s", "argument.entity.selector.self");
        offer(where, "@e", "argument.entity.selector.allEntities");
        offer(where, "@n", "argument.entity.selector.nearestEntity");
    };
    switch (parser.suggests) {
        case P::kNothing: break;
        case P::kNameOrSelector:
            names(at);
            if (allow_selectors) selectors(at);
            break;
        case P::kName: names(from); break;
        case P::kSelector: selectors(at - 1); break;
        case P::kOpenOptions: offer(at, "[", {}); break;
        case P::kOptionsKey:  // EntitySelectorOptions.suggestNames
            for (const std::string_view key : kOptions)
                if (parser.usable(key) && key.starts_with(typed))
                    offer(at, std::string(key) + "=", "argument.entity.options." + std::string(key) + ".description");
            break;
        case P::kNextOrClose:
            offer(at, ",", {});
            offer(at, "]", {});
            break;
        case P::kSortValue:
            for (const std::string_view how : {"nearest", "furthest", "random", "arbitrary"})
                if (how.starts_with(typed)) offer(at, how, {});
            break;
        case P::kGamemodeValue: {
            const bool negated = typed.starts_with('!');
            const std::string_view prefix = std::string_view(typed).substr(negated ? 1 : 0);
            for (const std::string_view mode : kGameModes) {
                if (!mode.starts_with(prefix)) continue;
                if ((typed.empty() || negated) && parser.gamemode.can_parse(true)) offer(at, "!" + std::string(mode), {});
                if (!negated && parser.gamemode.can_parse(false)) offer(at, mode, {});
            }
            break;
        }
        case P::kTypeValue: {  // SharedSuggestionProvider.suggestResource(names, builder, prefix)
            const auto each = [&](std::string_view prefix, auto&& all) {
                // filterResources: behind what is typed of the prefix ("Strings.commonPrefix"); of one that is not begun, nothing
                usize common = 0;
                while (common < typed.size() && common < prefix.size() && typed[common] == prefix[common]) ++common;
                if (!typed.empty() && !prefix.empty() && common == 0) return;
                const std::string_view rest = std::string_view(typed).substr(common);
                all([&](std::string_view id) {
                    if (suggests_resource(rest, id)) offer(at, std::string(prefix) + std::string(id), {});
                });
            };
            const auto types = [&](auto&& fn) {
                for (u32 t = 0; t < proto::gen::entity_type::kCount; ++t) fn(world::entity_type_name(t));
            };
            const auto tags = [&](auto&& fn) {
                each_tag("minecraft:entity_type", [&](std::string_view id) {
                    if (std::find(parser.type.tags.begin(), parser.type.tags.end(), id) == parser.type.tags.end()) fn(id);
                });
            };
            if (parser.type.can_parse(true)) each("!", types);
            if (parser.type.can_parse(false)) each("", types);
            if (parser.type.state != Invertable::kSingle) each("#", tags), each("!#", tags);
            break;
        }
    }
}

// ---------------------------------------------------------------------------- blocks and items

bool BlockArg::test(world::BlockState s) const {
    const u32 b = world::block_of(s);
    const u32 offset = s - world::block_info(b).first_state;
    if (!is_tag) {
        if (b != block) return false;
        for (const auto& [index, value] : given) {
            const world::BlockProperty p = world::block_property(b, index);
            if (offset / p.stride % p.values.size() != value) return false;
        }
        return true;
    }
    if (std::find(tag_blocks.begin(), tag_blocks.end(), b) == tag_blocks.end()) return false;
    for (const auto& [name, value] : tag_given) {  // TagPredicate: the block has the property, and with this value
        bool matched = false;
        for (u32 i = 0, n = world::block_property_count(b); i < n && !matched; ++i) {
            const world::BlockProperty p = world::block_property(b, i);
            matched = p.name == name && p.values[offset / p.stride % p.values.size()] == value;
        }
        if (!matched) return false;
    }
    return true;
}

// BlockStateParser.parse: `predicate` is its forTesting - a tag may stand for the block.
bool parse_nbt(std::string_view line, u32& cursor, bool compound, std::vector<u8>& out, Error& err);

bool parse_block(std::string_view line, u32& cursor, bool predicate, BlockArg& out, Error& err) {
    Reader r{line, cursor};
    out = {};
    std::string id;
    const u32 start = r.at;
    if (r.can_read() && r.peek() == '#') {  // readTag
        if (!predicate) {
            err = here(r, tr("argument.block.tag.disallowed"));
            return false;
        }
        ++r.at;
        if (!read_identifier(r, id, err)) return false;
        out.is_tag = true;
        if (!tag_members("minecraft:block", id, out.tag_blocks)) {
            err = at(start, tr("arguments.block.tag.unknown").arg(id));
            return false;
        }
    } else {  // readBlock
        if (!read_identifier(r, id, err)) return false;
        out.block = world::find_block(id);
        if (out.block == world::kNoId) {
            err = at(start, tr("argument.block.id.invalid").arg(id));
            return false;
        }
        out.state = world::block_info(out.block).default_state;
    }
    if (r.can_read() && r.peek() == '[') {  // readProperties / readVagueProperties
        ++r.at;
        r.skip_whitespace();
        u32 value_start = ~0u;
        while (r.can_read() && r.peek() != ']') {
            r.skip_whitespace();
            const u32 key_start = r.at;
            std::string key, value;
            if (!read_string(r, key, err)) return false;
            const u32 properties = out.is_tag ? 0 : world::block_property_count(out.block);
            u32 index = 0;
            world::BlockProperty property{};
            if (!out.is_tag) {
                for (; index < properties; ++index) {
                    property = world::block_property(out.block, index);
                    if (property.name == key) break;
                }
                if (index == properties) {
                    err = at(key_start, tr("argument.block.property.unknown").arg(id).arg(key));
                    return false;
                }
            }
            const bool duplicate =
                out.is_tag
                    ? std::any_of(out.tag_given.begin(), out.tag_given.end(), [&](const auto& g) { return g.first == key; })
                    : std::any_of(out.given.begin(), out.given.end(), [&](const auto& g) { return g.first == index; });
            if (duplicate) {
                err = at(key_start, tr("argument.block.property.duplicate").arg(key).arg(id));
                return false;
            }
            r.skip_whitespace();
            if (!r.can_read() || r.peek() != '=') {
                // (For a tag vanilla first puts the cursor back on the key.)
                err = at(out.is_tag ? key_start : r.at, tr("argument.block.property.novalue").arg(key).arg(id));
                return false;
            }
            ++r.at;
            r.skip_whitespace();
            value_start = r.at;
            if (!read_string(r, value, err)) return false;
            if (out.is_tag) {
                out.tag_given.emplace_back(std::move(key), std::move(value));
            } else {
                // Property.getValue: the name of a value - or, for a number, anything Integer.parseInt reads as it.
                u32 v = 0;
                for (; v < property.values.size(); ++v) {
                    if (property.values[v] == value) break;
                    i32 want = 0, got = 0;
                    const std::string_view name = property.values[v];
                    const auto a = std::from_chars(name.data(), name.data() + name.size(), want);
                    const auto b = std::from_chars(value.data(), value.data() + value.size(), got);
                    if (a.ec == std::errc() && a.ptr == name.data() + name.size() && b.ec == std::errc() &&
                        b.ptr == value.data() + value.size() && want == got)
                        break;
                }
                if (v == property.values.size()) {
                    err = at(value_start, tr("argument.block.property.invalid").arg(id).arg(value).arg(key));
                    return false;
                }
                // BlockState.setValue: the same state with this one value changed.
                const u32 first = world::block_info(out.block).first_state;
                const u32 now = (out.state - first) / property.stride % static_cast<u32>(property.values.size());
                out.state = static_cast<world::BlockState>(out.state + (static_cast<i32>(v) - static_cast<i32>(now)) *
                                                                           static_cast<i32>(property.stride));
                out.given.emplace_back(static_cast<u16>(index), static_cast<u16>(v));
            }
            r.skip_whitespace();
            if (!r.can_read()) continue;
            value_start = ~0u;
            if (r.peek() == ',') {
                ++r.at;
            } else if (r.peek() != ']') {
                err = here(r, tr("argument.block.property.unclosed"));
                return false;
            }
        }
        if (!r.can_read()) {
            if (out.is_tag && value_start != ~0u) r.at = value_start;
            err = here(r, tr("argument.block.property.unclosed"));
            return false;
        }
        ++r.at;
    }
    if (r.can_read() && r.peek() == '{') {  // readNbt: TagParser.parseCompoundAsArgument
        if (!parse_nbt(line, r.at, true, out.nbt, err)) return false;
    }
    cursor = r.at;
    return true;
}

// ItemParser.parse / ItemPredicateArgument: the item (for a predicate also a tag, or '*').
namespace {

// ItemParser.State.readComponents: "[type=value,!type]" - a value is a tag as text, read by the
// component's Codec. `r` stands on the '['.
bool item_components(Reader& r, item::PatchId& out, Error& err) {
    const auto expect = [&](char c) {  // StringReader.expect
        if (r.can_read() && r.peek() == c) {
            ++r.at;
            return true;
        }
        err = here(r, tr("parsing.expected").arg(std::string_view(&c, 1)));
        return false;
    };
    ++r.at;
    item::PatchBuilder patch;
    bool seen[item::component::kCount] = {};
    while (r.can_read() && r.peek() != ']') {
        r.skip_whitespace();
        const bool removed = r.can_read() && r.peek() == '!';
        if (removed) ++r.at;
        // readComponentType
        if (!r.can_read()) {
            err = here(r, tr("arguments.item.component.expected"));
            return false;
        }
        const u32 name_at = r.at;
        std::string id;
        if (!read_identifier(r, id, err)) return false;
        const u32 type = item::find_component(id);
        // (Three components have no Codec in vanilla either - they only travel: no such component, to a command.)
        if (type == item::kNoComponent || item::transient(type)) {
            err = at(name_at, tr("arguments.item.component.unknown").arg(id));
            return false;
        }
        if (seen[type]) {
            err = {tr("arguments.item.component.repeated").arg(id), -1};  // (create: no place)
            return false;
        }
        seen[type] = true;
        if (removed) {
            patch.remove(type);
            r.skip_whitespace();
        } else if (!item::has_codec(type)) {  // a component vanilla has and this server does not read
            err = at(name_at, unsupported("Items with the component " + id));
            return false;
        } else {
            r.skip_whitespace();
            if (!expect('=')) return false;
            r.skip_whitespace();
            const u32 value_at = r.at;
            std::vector<u8> tag;
            if (!parse_nbt(r.s, r.at, false, tag, err)) return false;
            nbt::Doc doc;
            base::ByteBuf value;
            const item::Verdict v = doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone
                                        ? item::Verdict::kMalformed
                                        : item::value_from_nbt(type, doc.root(), value);
            if (v != item::Verdict::kOk) {
                // Vanilla says what its Codec missed, in DataFixerUpper's words; those are not ours to repeat.
                err = at(value_at, tr("arguments.item.component.malformed")
                                       .arg(id)
                                       .arg(v == item::Verdict::kMalformed ? "Not a valid value of this component"
                                                                           : "A value this server does not read yet"));
                return false;
            }
            patch.set(type, {value.data, value.len});
            r.skip_whitespace();
        }
        if (!r.can_read() || r.peek() != ',') break;
        ++r.at;
        r.skip_whitespace();
        if (!r.can_read()) {
            err = here(r, tr("arguments.item.component.expected"));
            return false;
        }
    }
    if (!expect(']')) return false;
    if (patch.build(out) != item::Verdict::kOk) {
        err = here(r, Text::literal("These components are more than a stack may carry on this server"));
        return false;
    }
    return true;
}

}  // namespace

// An item is ItemParser's, which puts the cursor back in front of the name. (A predicate: server/commands/item_predicate.cpp.)
bool parse_item(std::string_view line, u32& cursor, bool predicate, ItemArg& out, Error& err) {
    if (predicate) return parse_item_predicate(line, cursor, out, err);
    Reader r{line, cursor};
    out = {};
    std::string id;
    const u32 start = r.at;
    if (!read_identifier(r, id, err)) return false;
    out.item = world::find_item(id);
    if (out.item == world::kNoId) {
        err = at(start, tr("argument.item.id.invalid").arg(id));
        return false;
    }
    item::PatchId patch = 0;
    if (r.can_read() && r.peek() == '[' && !item_components(r, patch, err)) return false;
    out.stack = item::ItemStack(out.item, out.item ? 1 : 0, item::sanitized(out.item, patch));
    cursor = r.at;
    return true;
}

// ---------------------------------------------------------------------------- NBT

bool parse_nbt(std::string_view line, u32& cursor, bool compound, std::vector<u8>& out, Error& err) {
    base::ByteBuf tag;
    nbt::SnbtError why;
    const bool ok = compound ? nbt::read_snbt_compound(line, cursor, tag, why) : nbt::read_snbt(line, cursor, tag, why);
    if (!ok) {
        Text message = why.key.empty() ? Text::literal(why.arg) : tr(why.key);
        if (why.has_arg) message.arg(why.arg);
        err = at(why.cursor, std::move(message));
        return false;
    }
    out.assign(tag.data, tag.data + tag.len);
    return true;
}

namespace {

// NbtPathArgument.isAllowedInUnquotedName
bool in_path_name(char c) {
    return c != ' ' && c != '"' && c != '\'' && c != '[' && c != ']' && c != '.' && c != '{' && c != '}';
}

// A Java string as the bytes a tag holds its names in.
std::string mutf8(std::string_view utf8) {
    std::string out(proto::mutf8_bound(utf8), '\0');
    u8* const begin = reinterpret_cast<u8*>(out.data());
    out.resize(static_cast<usize>(proto::put_mutf8(begin, utf8) - begin));
    return out;
}

// NbtPathArgument.parseNode
bool path_node(Reader& r, bool first, nbt::Path::Node& node, Error& err) {
    using Node = nbt::Path::Node;
    const auto invalid = [&] {
        err = here(r, tr("arguments.nbtpath.node.invalid"));
        return false;
    };
    const auto expect = [&](char c) {  // StringReader.expect
        if (r.can_read() && r.peek() == c) {
            ++r.at;
            return true;
        }
        err = here(r, tr("parsing.expected").arg(std::string_view(&c, 1)));
        return false;
    };
    const char next = r.peek();
    if (next == '{') {
        if (!first) return invalid();
        node.kind = Node::kMatchRoot;
        return parse_nbt(r.s, r.at, true, node.pattern, err);
    }
    if (next == '[') {
        ++r.at;
        // Vanilla peeks without looking whether there is anything left, and what the line gets
        // for an answer is the exception of String.charAt (ArgumentCommandNode.parse wraps it).
        if (!r.can_read()) {
            const std::string n = std::to_string(r.s.size());
            err = here(r, tr("command.exception").arg("Index " + n + " out of bounds for length " + n));
            return false;
        }
        if (r.peek() == '{') {
            node.kind = Node::kMatchElement;
            return parse_nbt(r.s, r.at, true, node.pattern, err) && expect(']');
        }
        if (r.peek() == ']') {
            ++r.at;
            node.kind = Node::kAll;
            return true;
        }
        node.kind = Node::kIndex;
        return read_int(r, node.index, err) && expect(']');
    }
    std::string name;
    if (next == '"' || next == '\'') {
        if (!read_string(r, name, err)) return false;
    } else {  // readUnquotedName
        const u32 start = r.at;
        while (r.can_read() && in_path_name(r.peek())) ++r.at;
        if (r.at == start) return invalid();
        name.assign(r.s.substr(start, r.at - start));
    }
    // readObjectNode
    if (name.empty()) return invalid();
    node.name = mutf8(name);
    if (node.name.size() > nbt::kMaxStringBytes) return invalid();  // (no tag can be saved with such a name: writeUTF throws)
    node.kind = Node::kChild;
    if (r.can_read() && r.peek() == '{') {
        node.kind = Node::kMatchObject;
        return parse_nbt(r.s, r.at, true, node.pattern, err);
    }
    return true;
}

}  // namespace

bool parse_nbt_path(std::string_view line, u32& cursor, nbt::Path& out, Error& err) {
    Reader r{line, cursor};
    out = {};
    bool first = true;
    while (r.can_read() && r.peek() != ' ') {
        nbt::Path::Node node;
        if (!path_node(r, first, node, err)) return false;
        node.end = r.at - cursor;
        out.nodes.push_back(std::move(node));
        first = false;
        if (r.can_read()) {
            const char next = r.peek();
            if (next != ' ' && next != '[' && next != '{') {
                if (next != '.') {
                    err = here(r, tr("parsing.expected").arg("."));
                    return false;
                }
                ++r.at;
            }
        }
    }
    // "nodeToOriginalPosition.put(node, ...)": a map by the node itself, and every "[]" is one (AllElementsNode.INSTANCE) - so
    // each of them ends, where an error names it, where the last one does.
    u32 last_all = 0;
    for (const nbt::Path::Node& n : out.nodes)
        if (n.kind == nbt::Path::Node::kAll) last_all = n.end;
    for (nbt::Path::Node& n : out.nodes)
        if (n.kind == nbt::Path::Node::kAll) n.end = last_all;
    out.text.assign(line.substr(cursor, r.at - cursor));
    cursor = r.at;
    return true;
}

// ---------------------------------------------------------------------------- what a text component is read with

namespace {

// CompilableString.CommandParserHelper: a string that is an argument, and nothing behind it (SelectorContents, NbtContents and
// its sources: text/component.hpp).
template <class Read>
bool whole(std::string_view text, Read&& read) {
    u32 cursor = 0;
    Error none;
    return read(cursor, none) && cursor == text.size();
}
[[maybe_unused]] const bool compilers_set =
    (text::set_compilers(
         {.selector =
              [](std::string_view text) {
                  Selector s;
                  return whole(text,
                               [&](u32& at, Error& err) { return parse_selector(text, at, Type::kEntities, true, s, err); });
              },
          .path =
              [](std::string_view text) {
                  nbt::Path p;
                  return whole(text, [&](u32& at, Error& err) { return parse_nbt_path(text, at, p, err); });
              },
          .position =
              [](std::string_view text) {
                  Coordinates c;
                  return whole(text, [&](u32& at, Error& err) { return parse_coordinates(text, at, Type::kBlockPos, c, err); });
              }}),
     true);

}  // namespace

// ---------------------------------------------------------------------------- what a data pack would have, or written out

namespace {

// ResourceOrIdArgument.parse: the name of an element of the registry - which there has to be, a pack's or the jar's: `out` is
// then that name and nothing else, and what is behind it is found when the line runs -, or one written out as its DIRECT_CODEC
// reads it: which has no name in quotes, but for a modifier and a slot source (each a list of one, then). What is wrong is said
// in words of our own (vanilla's are DataFixerUpper's, and not ours to repeat).
template <class T, class Read>
bool resource_or_id(Reader& r, const packs::Library* packs, LootRegistry registry, Read&& read, std::shared_ptr<const T>& out,
                    Error& err) {
    static const packs::Library kNoPacks;
    const packs::Library* const there = packs ? packs : &kNoPacks;
    // createGrammar: an identifier that is not empty (IdentifierParseRule, which passes over whitespace), else a value.
    Reader name = r;
    name.skip_whitespace();
    const u32 from = name.at;
    std::string id, why;
    auto made = std::make_shared<T>();
    if (Error none; read_identifier(name, id, none) && name.at != from) {
        if (!loot_name_there(there, registry, id)) {
            err = here(name, tr("argument.resource_or_id.no_such_element").arg(id).arg(loot_registry_name(registry)));
            return false;
        }
        if constexpr (!std::is_same_v<T, LootTable>) made->kind = T::kNamed;
        if constexpr (std::is_same_v<T, LootNumber>) made->whole = registry == LootRegistry::kInt;
        made->name = std::move(id);
        r.at = name.at;
        return out = std::move(made), true;
    }
    std::vector<u8> tag;
    if (!parse_nbt(r.s, r.at, false, tag, err)) return false;
    // (The readers call themselves for what lies in what: no deeper than any pack goes, where vanilla goes as deep as a tag may.)
    constexpr nbt::Limits kNested{nbt::kTrusted.quota, 128};
    nbt::Doc doc;
    LootReading reading{there, why};
    if (doc.parse(tag, nbt::Form::kNameless, kNested) != nbt::Error::kNone)
        why = "It is nested deeper than this server reads";
    else if (doc.root().type == nbt::kString && !std::is_same_v<T, ItemModifier> && !std::is_same_v<T, SlotSource>)
        why = "A name is written without quotes";
    else if (read(reading, doc.root(), *made))
        return out = std::move(made), true;
    err = here(r, tr("argument.resource_or_id.failed_to_parse").arg(why));
    return false;
}

}  // namespace

// SlotSourceArgument.parse: a range of slots by its name, or a slot source.
bool parse_slot_source(std::string_view line, u32& cursor, const packs::Library* packs, std::string& name,
                       std::shared_ptr<const SlotSource>& out, Error& err) {
    Reader r{line, cursor};
    name.clear();
    const std::string_view rest = line.substr(cursor);
    const std::string_view word = rest.substr(0, rest.find(' '));  // SlotRanges.tryRead
    if (const item::SlotRange* range = item::slot_range(word)) {
        out = std::make_shared<SlotSource>(SlotSource::named(*range));
        name = range->name;
        cursor += static_cast<u32>(word.size());
        return true;
    }
    const auto read = [](LootReading& reading, nbt::Tag tag, SlotSource& into) { return read_slot_source(reading, tag, into); };
    if (!resource_or_id<SlotSource>(r, packs, LootRegistry::kSlotSource, read, out, err)) return false;
    if (out->kind == SlotSource::kNamed) name = out->name;  // "holder.getRegisteredNameIfPresent()"
    cursor = r.at;
    return true;
}

bool parse_feature(std::string_view line, u32& cursor, std::string& name, i32& row, Error& err) {
    // (As resource_or_id reads it. The registry is vanilla's own, and full.)
    Reader word{line, cursor};
    word.skip_whitespace();
    const u32 from = word.at;
    if (Error none; read_identifier(word, name, none) && word.at != from) {
        const u32 found = name.starts_with("minecraft:") ? worldgen::find_feature(std::string_view(name).substr(10)) : ~0u;
        if (found == ~0u) {
            err = here(word, tr("argument.resource_or_id.no_such_element").arg(name).arg("minecraft:worldgen/feature"));
            return false;
        }
        row = static_cast<i32>(found);
        cursor = word.at;
        return true;
    }
    Reader r{line, cursor};
    std::vector<u8> tag;
    if (!parse_nbt(r.s, r.at, false, tag, err)) return false;
    err = here(r, tr("argument.resource_or_id.failed_to_parse").arg("This server places a feature by its name alone"));
    return false;
}

bool parse_loot(std::string_view line, u32& cursor, const packs::Library* packs, Type type, Value& out, Error& err) {
    Reader r{line, cursor};
    bool ok = false;
    switch (type) {
        case Type::kLootTable:
            ok = resource_or_id<LootTable>(
                r, packs, LootRegistry::kTable,
                [](LootReading& reading, nbt::Tag tag, LootTable& into) { return read_loot_table(reading, tag, into); },
                out.table, err);
            if (ok) out.text = out.table->name;
            break;
        case Type::kLootPredicate:
            ok = resource_or_id<LootCondition>(
                r, packs, LootRegistry::kPredicate,
                [](LootReading& reading, nbt::Tag tag, LootCondition& into) { return read_condition(reading, tag, into); },
                out.condition, err);
            break;
        case Type::kLootModifier:
            ok = resource_or_id<ItemModifier>(
                r, packs, LootRegistry::kModifier,
                [](LootReading& reading, nbt::Tag tag, ItemModifier& into) { return read_item_modifier(reading, tag, into); },
                out.modifier, err);
            break;
        default: {  // kIntProvider, kFloatProvider
            const bool whole = type == Type::kIntProvider;
            ok = resource_or_id<LootNumber>(
                r, packs, whole ? LootRegistry::kInt : LootRegistry::kFloat,
                [whole](LootReading& reading, nbt::Tag tag, LootNumber& into) { return read_number(reading, tag, whole, into); },
                out.provider, err);
            if (ok && out.provider->kind == LootNumber::kNamed) out.text = out.provider->name;
        }
    }
    if (ok) cursor = r.at;
    return ok;
}

// SlotArgument.parse: the name of a range that is one slot. Both errors are told behind it.
bool parse_slot(std::string_view line, u32& cursor, i32& slot, Error& err) {
    Reader r{line, cursor};
    const std::string_view rest = line.substr(cursor);
    const std::string_view word = rest.substr(0, rest.find(' '));
    r.at += static_cast<u32>(word.size());
    const item::SlotRange* const range = item::slot_range(word);
    if (!range || range->slots.size() != 1) {
        err = here(r, tr(range ? "slot.only_single_allowed" : "slot.unknown").arg(word));
        return false;
    }
    slot = range->slots[0];
    cursor = r.at;
    return true;
}

// ---------------------------------------------------------------------------- what a command shows

bool parse_particle(std::string_view line, u32& cursor, i32& type, std::vector<u8>& wire, Error& err) {
    Reader r{line, cursor};
    std::string id;  // readParticleType
    if (!read_identifier(r, id, err)) return false;
    const u32 found = find_particle(id);
    if (found == kNoParticle) {
        err = here(r, tr("particle.notFound").arg(id));
        return false;
    }
    std::vector<u8> tag;  // "reader.canRead() && reader.peek() == '{'": its options, or none
    if (r.can_read() && r.peek() == '{' && !parse_nbt(line, r.at, false, tag, err)) return false;
    nbt::Doc doc;
    if (!tag.empty()) doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted);
    Particle made;
    std::string why;
    if (read_particle_options(found, doc.root(), made, why) != item::Verdict::kOk) {
        err = {tr("particle.invalidOptions").arg(why), -1};  // (create: no place. Vanilla's words for why are DataFixerUpper's.)
        return false;
    }
    type = static_cast<i32>(found);
    wire = std::move(made.wire);
    cursor = r.at;
    return true;
}

bool parse_dialog(std::string_view line, u32& cursor, i32& id, std::vector<u8>& written, Error& err) {
    // (ResourceOrIdArgument.createGrammar, as resource_or_id has it - of a registry that is not empty.)
    Reader name{line, cursor};
    name.skip_whitespace();
    const u32 from = name.at;
    std::string text;
    if (Error none; read_identifier(name, text, none) && name.at != from) {
        id = item::find_dialog(text);
        if (id < 0) {
            err = here(name, tr("argument.resource_or_id.no_such_element").arg(text).arg("minecraft:dialog"));
            return false;
        }
        written.clear();
        cursor = name.at;
        return true;
    }
    Reader r{line, cursor};
    std::vector<u8> tag;
    if (!parse_nbt(line, r.at, false, tag, err)) return false;
    nbt::Doc doc;
    base::ByteBuf out;
    std::string why = "It is nested deeper than this server reads";
    if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        item::inline_dialog_from_nbt(doc.root(), out, &why) != text::Result::kOk) {
        err = here(r, tr("argument.resource_or_id.failed_to_parse").arg(why));
        return false;
    }
    id = -1;
    written.assign(out.data, out.data + out.len);
    cursor = r.at;
    return true;
}

bool parse_int_range(std::string_view line, u32& cursor, Range& out, Error& err) {
    Reader r{line, cursor};
    out = {};
    if (!read_range(r, true, false, out, err)) return false;
    cursor = r.at;
    return true;
}
bool parse_float_range(std::string_view line, u32& cursor, Range& out, Error& err) {
    Reader r{line, cursor};
    out = {};
    if (!read_range(r, false, false, out, err)) return false;
    cursor = r.at;
    return true;
}

// "Pattern.compile("^([-A-Fa-f0-9]+)")", then UUID.fromString of that.
bool parse_uuid_argument(std::string_view line, u32& cursor, Uuid& out, Error& err) {
    u32 end = cursor;
    const auto allowed = [](char c) {
        return c == '-' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    while (end < line.size() && allowed(line[end])) ++end;
    if (end == cursor || end - cursor > 36 || !parse_uuid(line.substr(cursor, end - cursor), out)) {
        err = at(cursor, tr("argument.uuid.invalid"));
        return false;
    }
    cursor = end;
    return true;
}

}  // namespace server::cmd
