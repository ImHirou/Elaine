// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/attributes.hpp"

#include <yyjson.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

#include "base/buf.hpp"
#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "server/packs/json.hpp"
#include "server/save/particle_tags.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace {

namespace env = proto::gen::environment;
namespace sp = proto::gen::spawning;
using Kind = env::Kind;
using Op = AttributeOp;
using LeftOut = std::function<void(const std::string&)>;

constexpr std::string_view kOps[] = {"override", "alpha_blend", "add",    "subtract", "multiply", "blend_to_gray",
                                     "minimum",  "maximum",     "and",    "nand",     "or",       "nor",
                                     "xor",      "xnor",        "append", "overlay"};
constexpr std::string_view kTriStates[] = {"true", "false", "default"};
constexpr std::string_view kMoonPhases[] = {"full_moon", "waning_gibbous",  "third_quarter", "waning_crescent",
                                            "new_moon",  "waxing_crescent", "first_quarter", "waxing_gibbous"};
constexpr std::string_view kBedRules[] = {"always", "when_dark", "never"};
// MobCategory, by its names in files.
constexpr std::string_view kCategories[] = {
    "monster", "creature", "ambient", "axolotls", "underground_water_creature", "water_creature", "water_ambient", "misc"};
static_assert(std::size(kCategories) == sp::kCategories);

constexpr usize kMostParticle = 1024;  // of one's options, on the wire: a biome's goes to everybody who joins

constexpr u32 bit(Op op) { return 1u << static_cast<u32>(op); }
// AttributeModifier.*_LIBRARY: what an argument of a type may do to it, beside standing in its place.
constexpr u32 library(Kind kind) {
    switch (kind) {
        case Kind::kBoolean:
            return bit(Op::kAnd) | bit(Op::kNand) | bit(Op::kOr) | bit(Op::kNor) | bit(Op::kXor) | bit(Op::kXnor);
        case Kind::kFloat:
        case Kind::kAngleDegrees:
            return bit(Op::kAlphaBlend) | bit(Op::kAdd) | bit(Op::kSubtract) | bit(Op::kMultiply) | bit(Op::kMinimum) |
                   bit(Op::kMaximum);
        case Kind::kInteger:
            return bit(Op::kAdd) | bit(Op::kSubtract) | bit(Op::kMultiply) | bit(Op::kMinimum) | bit(Op::kMaximum);
        case Kind::kRgbColor:
        case Kind::kArgbColor:
            return bit(Op::kAlphaBlend) | bit(Op::kAdd) | bit(Op::kSubtract) | bit(Op::kMultiply) | bit(Op::kBlendToGray);
        case Kind::kAmbientParticles: return bit(Op::kAppend);
        case Kind::kMobSpawnSettings: return bit(Op::kOverlay);
        case Kind::kTriState:
        case Kind::kMoonPhase:
        case Kind::kActivity:
        case Kind::kBedRule:
        case Kind::kParticle:
        case Kind::kBackgroundMusic:
        case Kind::kAmbientSounds: break;
    }
    return 0;
}

// ---------------------------------------------------------------------------- colours

u32 channel(float v) { return static_cast<u32>(proto::java_int(std::floor(v * 255.0f))) & 255; }    // as8BitChannel
float channel_of(u32 argb, u32 shift) { return static_cast<float>(argb >> shift & 255) / 255.0f; }  // from8BitChannel

// hexColor(digits): "#" and as many of them.
bool hex(std::string_view text, usize digits, u32& out) {
    if (text.size() != digits + 1 || text[0] != '#') return false;
    out = 0;
    for (const char c : text.substr(1)) {
        const u32 v = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : 16;
        if (v == 16) return false;
        out = out << 4 | v;
    }
    return true;
}
std::vector<u8> hex_tag(u32 argb, usize digits) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::vector<u8> out{nbt::kString, 0, static_cast<u8>(digits + 1), '#'};
    for (usize i = digits; i-- > 0;) out.push_back(static_cast<u8>(kDigits[argb >> (4 * i) & 15]));
    return out;
}

// STRING_RGB_COLOR and STRING_ARGB_COLOR, and as vectors (STRING_RGB_VEC3_COLOR, STRING_ARGB_VEC4_COLOR): `floats` - an attribute
// is kept as floats, and what is told of it is made of them again.
u32 colour(Record& in, std::string_view key, bool alpha, bool floats) {
    const usize digits = alpha ? 8 : 6;
    yyjson_val* const v = in.look(key).json;
    u32 argb = 0;
    if (!v) return in.no("No key " + std::string(key)), 0;
    if (yyjson_is_str(v) && hex(text_of(v), digits, argb)) {
        if (!alpha) argb |= 0xff000000u;
    } else if (yyjson_is_num(v)) {
        argb = static_cast<u32>(Record::int_of(v));
    } else if (yyjson_is_arr(v) && yyjson_arr_size(v) == (alpha ? 4 : 3)) {
        float of[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(v, i, n, one) {
            if (!yyjson_is_num(one)) return in.no("Not a number in the color " + std::string(key)), 0;
            of[i] = static_cast<float>(yyjson_get_num(one));
        }
        argb = channel(of[3]) << 24 | channel(of[0]) << 16 | channel(of[1]) << 8 | channel(of[2]);
        floats = false;
    } else {
        return in.no("Not a color: " + std::string(key)), 0;
    }
    if (floats)
        argb = channel(channel_of(argb, 24)) << 24 | channel(channel_of(argb, 16)) << 16 | channel(channel_of(argb, 8)) << 8 |
               channel(channel_of(argb, 0));
    in.say(key, hex_tag(argb, digits));
    return argb;
}

// ---------------------------------------------------------------------------- what a value is

// ParticleTypes.CODEC
void particle(Record& in, std::string_view key) {
    const nbt::Tag tag = in.look(key).tag;
    if (!in.has(key)) return void(in.no("No key " + std::string(key)));
    const nbt::Tag type = tag.type == nbt::kCompound ? tag.get("type") : nbt::Tag{};
    proto::Identifier id;
    std::string name = type.type == nbt::kString ? nbt::to_utf8(type.str()) : std::string();
    if (proto::parse_identifier(name, id)) name = std::string(id.ns) + ":" + std::string(id.path);
    const u32 number = find_particle(name);
    Particle out;
    std::string wrong = "Unknown registry key in minecraft:particle_type: " + name;
    if (number == kNoParticle || read_particle_options(number, tag, out, wrong) != item::Verdict::kOk)
        return void(in.no(std::string(key) + ": " + wrong));
    if (out.wire.size() > kMostParticle) in.no(std::string(key) + ": It has more options than there is room for");
    in.say(key, out.tag);
}

void music(Record& in) {  // Music.CODEC
    in.sound("sound");
    in.whole("min_delay", 0), in.whole("max_delay", 0);
    in.flag_or("replace_current_music", false);
}

MobSpawns mob_spawns(const Reading& r, Record& in, const LeftOut& left_out) {  // MobSpawnSettings.CODEC
    MobSpawns out;
    for (const auto& [name, at] : in.members("spawns_by_category")) {
        const auto category = static_cast<usize>(std::ranges::find(kCategories, name) - std::begin(kCategories));
        if (category == std::size(kCategories)) return in.no("Unknown element name:" + std::string(name)), out;
        std::string why;
        if (!read_spawners(r, at, why, out.of[category], left_out)) return in.no(std::move(why)), out;
        out.named[category] = true;
    }
    for (const auto& [name, at] : in.members("spawn_costs")) {
        proto::Identifier id;
        const u32 type = proto::parse_identifier(name, id)
                             ? r.numbers.find("entity_type", std::string(id.ns) + ":" + std::string(id.path))
                             : Numbers::kNone;
        if (type == Numbers::kNone)
            return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:entity_type]: " + std::string(name)),
                   out;
        std::string why;
        Record cost(r, at.json, at.tag, why);
        const double budget = cost.real("energy_budget"), charge = cost.real("charge");
        if (!cost.good()) return in.no("spawn_costs: " + why), out;
        const auto same = std::ranges::find(out.costs, type, &MobSpawns::Cost::type);
        if (same != out.costs.end()) return in.no("Duplicate entry for key: '" + std::string(name) + "'"), out;
        out.costs.push_back({type, charge, budget});
    }
    return out;
}

// AttributeType.valueCodec, and what range the attribute has (EnvironmentAttribute.valueCodec).
void value(const Reading& r, Record& in, std::string_view key, const env::Attribute& of, AttributeWord& out,
           const LeftOut& left_out) {
    switch (of.kind) {
        case Kind::kBoolean: out.whole = in.flag(key); break;
        case Kind::kTriState: {  // "Codec.either(Codec.BOOL, fromEnum)", and written so as well
            yyjson_val* const v = in.look(key).json;
            if (yyjson_is_bool(v)) return void(out.whole = in.flag(key) ? 0 : 1);
            if (const std::string_view name = text_of(v); yyjson_is_str(v) && (name == kTriStates[0] || name == kTriStates[1])) {
                const u8 said[] = {nbt::kByte, name == kTriStates[0]};
                in.say(key, said);
            }
            out.whole = static_cast<i32>(in.one_of(key, kTriStates));
            break;
        }
        case Kind::kFloat:
        case Kind::kAngleDegrees: {
            // (AttributeRange.validate compares floats, to which a nought with a sign is one: Record's own range would refuse
            // it.)
            const float its = in.number(key);
            if (!(its >= of.least && its <= of.most)) in.no("Value is out of the range of " + std::string(of.name));
            out.number = its;
            break;
        }
        case Kind::kInteger: out.whole = in.whole(key); break;
        case Kind::kRgbColor: out.whole = static_cast<i32>(colour(in, key, false, true)); break;
        case Kind::kArgbColor: out.whole = static_cast<i32>(colour(in, key, true, true)); break;
        case Kind::kMoonPhase: out.whole = static_cast<i32>(in.one_of(key, kMoonPhases)); break;
        case Kind::kActivity: {
            const std::string name = in.id(key);
            constexpr std::string_view kOurs = "minecraft:";
            const auto& all = proto::gen::mobs::kActivityNames;
            const auto at = std::ranges::find_if(all, [&](std::string_view one) {
                return name.starts_with(kOurs) && std::string_view(name).substr(kOurs.size()) == one;
            });
            if (at == std::end(all))
                return void(in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:activity]: " + name));
            out.whole = static_cast<i32>(at - std::begin(all));
            break;
        }
        case Kind::kBedRule:
            in.within(key, [](Record& rule) {
                rule.one_of("can_sleep", kBedRules), rule.one_of("can_set_spawn", kBedRules);
                rule.flag_or("destroy_on_use", false), rule.flag_or("destroy_on_leave", false);
                rule.shown_text_or_none("error_message");
            });
            break;
        case Kind::kParticle: particle(in, key); break;
        case Kind::kAmbientParticles:
            in.each(key, [](Record& one) { particle(one, "particle"), one.number("probability", 0.0f, 1.0f); });
            break;
        case Kind::kBackgroundMusic:
            in.within(key, [](Record& its) {
                for (const std::string_view when : {"default", "creative", "underwater"}) its.within_if_there(when, music);
            });
            break;
        case Kind::kAmbientSounds:
            in.within(key, [](Record& its) {
                if (its.has("loop")) its.sound("loop");
                its.within_if_there("mood", [](Record& mood) {
                    mood.sound("sound");
                    mood.whole("tick_delay"), mood.whole("block_search_extent"), mood.real("offset");
                });
                // (An empty list is what it is where it is not there.)
                yyjson_val* const more = its.look("additions").json;
                if (more && !(yyjson_is_arr(more) && yyjson_arr_size(more) == 0))
                    its.each_or_one("additions", [](Record& one) { one.sound("sound"), one.real("tick_chance"); });
            });
            break;
        case Kind::kMobSpawnSettings:
            in.within(key, [&](Record& its) { out.spawns = std::make_shared<const MobSpawns>(mob_spawns(r, its, left_out)); });
            break;
    }
}

// AttributeModifier.argumentCodec
void argument(const Reading& r, Record& in, std::string_view key, const env::Attribute& of, AttributeWord& out,
              const LeftOut& left_out) {
    const bool colour_of = of.kind == Kind::kRgbColor || of.kind == Kind::kArgbColor;
    if (of.kind == Kind::kFloat || of.kind == Kind::kAngleDegrees) {
        if (out.op != Op::kAlphaBlend) return void(out.number = in.number(key));  // Codec.FLOAT
        // FloatWithAlpha.CODEC: "Codec.either(Codec.FLOAT, FULL_CODEC)", and one of no alpha is written as the number it is
        if (!Record::is_record(in.look(key).json)) return void(out.number = in.number(key));
        const Record::Both at = in.look(key);
        std::string why;
        {
            Record its(r, at.json, at.tag, why);
            out.number = its.number("value"), out.alpha = its.number_or("alpha", 1.0f, 0.0f, 1.0f);
            if (!its.good()) return void(in.no(why));
        }
        if (out.alpha != 1.0f)
            return in.within(key, [](Record& its) { its.number("value"), its.number_or("alpha", 1.0f, 0.0f, 1.0f); });
        const u32 bits = std::bit_cast<u32>(out.number);
        const u8 said[] = {nbt::kFloat, static_cast<u8>(bits >> 24), static_cast<u8>(bits >> 16), static_cast<u8>(bits >> 8),
                           static_cast<u8>(bits)};
        in.say(key, said);
        return;
    }
    if (of.kind == Kind::kBoolean) return void(out.whole = in.flag(key));
    if (of.kind == Kind::kInteger) return void(out.whole = in.whole(key));
    if (colour_of && out.op == Op::kBlendToGray)
        return in.within(key, [](Record& its) { its.number("brightness", 0.0f, 1.0f), its.number("factor", 0.0f, 1.0f); });
    if (colour_of) {
        // ArgbModifier: ALPHA_BLEND of either, MULTIPLY of what has an alpha; RgbModifier: all else
        const bool alpha = out.op == Op::kAlphaBlend || (out.op == Op::kMultiply && of.kind == Kind::kArgbColor);
        out.whole = static_cast<i32>(colour(in, key, alpha, true));
        return;
    }
    value(r, in, key, of, out, left_out);  // ListModifier, MobSpawnSettingsModifier: "attribute.valueCodec()"
}

// EnvironmentAttributeMap.Entry's codec: "Codec.either(attribute.valueCodec(), fullCodec)" - the value alone, which stands in the
// place of what holds without it, or {modifier, argument}. As it is read it is written into `said`, by its name in full: an entry
// of a compound. False, with `why`. `unbound`: Record's.
bool word(const Reading& r, const Record::Both& map, std::string_view key, const env::Attribute& of, base::ByteBuf* said,
          std::string& why, bool& unbound, AttributeWord& out, const LeftOut& left_out) {
    // (Who reads writes the entries, and the end of a compound behind them: that is the map's to write.)
    const auto read = [&](const Record::Both& of_what, std::string_view field, std::string& wrong, auto&& fn) {
        const usize from = said ? said->len : 0;
        bool good;
        {
            Record in(r, of_what.json, of_what.tag, wrong, said);
            in.spelled(field, of.name);
            fn(in);
            good = in.good(), unbound |= in.unbound();
        }
        if (said) said->len = good ? said->len - 1 : from;
        return good;
    };
    // (What an entry of a list says of itself it says once: of a value that turns out to be none it is nobody's. And no more of
    // it than whoever hears it will say: a list may have millions that are none.)
    constexpr usize kMostHeard = 32;
    std::vector<std::string> heard;
    const LeftOut hears = [&](const std::string& what) {
        if (heard.size() < kMostHeard) heard.push_back(what);
    };
    const auto tell = [&] {
        for (const std::string& what : heard) left_out(what);
        return true;
    };
    std::string first, second;
    if (read(map, key, first, [&](Record& in) { value(r, in, key, of, out, hears); })) return tell();
    heard.clear();
    out = {out.attribute, Op::kOverride, 0.0f, 1.0f, 0, nullptr};
    yyjson_val* const its = member(map.json, key);
    if (Record::is_record(its)) {
        std::string_view name = text_of(member(its, "modifier"));
        out.op = static_cast<Op>(std::ranges::find(kOps, name) - std::begin(kOps));
        const nbt::Tag inside = map.tag.type == nbt::kCompound ? map.tag.get(key) : nbt::Tag{};
        if (!yyjson_is_str(member(its, "modifier"))) {
            second = "Input does not contain a key [modifier]";
        } else if (name == kOps[0]) {
            if (read({its, inside}, "argument", second, [&](Record& in) { value(r, in, "argument", of, out, hears); }))
                return tell();
        } else if (name.empty() || static_cast<usize>(out.op) >= std::size(kOps) || !(library(of.kind) & bit(out.op))) {
            second = "Unknown element id: " + std::string(name);
        } else if (read(map, key, second, [&](Record& in) {
                       in.within(key, [&](Record& full) {
                           full.text("modifier");
                           argument(r, full, "argument", of, out, hears);
                       });
                   })) {
            return tell();
        }
    } else {
        second = "Not a map";
    }
    why = "Failed to parse either. First: " + first + "; Second: " + second + " (" + std::string(of.name) + ")";
    return false;
}

}  // namespace

bool AttributeWord::of_flag(bool subject) const {
    const bool its = whole != 0;
    switch (op) {
        case Op::kAnd: return its && subject;
        case Op::kNand: return !its || !subject;
        case Op::kOr: return its || subject;
        case Op::kNor: return !its && !subject;
        case Op::kXor: return its != subject;
        case Op::kXnor: return its == subject;
        default: return its;
    }
}

float AttributeWord::of_number(float subject) const {
    const env::Attribute& of = env::kAttributes[attribute];
    float its = number;
    switch (op) {
        case Op::kAlphaBlend: its = subject + alpha * (number - subject); break;  // "Mth.lerp(alpha, subject, value)"
        case Op::kAdd: its = subject + number; break;
        case Op::kSubtract: its = subject - number; break;
        case Op::kMultiply: its = subject * number; break;
        case Op::kMinimum: its = std::min(subject, number); break;
        case Op::kMaximum: its = std::max(subject, number); break;
        default: break;
    }
    // (Sums of what a file has may be infinite, and of those one no number: vanilla lets a NaN through its range, and here it is
    // the least there is.)
    if (std::isnan(its)) return of.least;
    return std::min(std::max(its, of.least), of.most);
}

bool read_spawners(const Reading& r, Record::Both at, std::string& why, std::vector<MobSpawns::Spawner>& out,
                   const LeftOut& left_out) {
    if (!yyjson_is_arr(at.json)) return why = "Not a json array of what spawns", false;
    constexpr u64 kSteps = 50;  // one read, and what is wrong with it written down
    if (!r.files.may().step(yyjson_arr_size(at.json) * kSteps)) return why = r.files.may().why(), false;
    std::vector<nbt::Tag> tags;
    if (at.tag.type == nbt::kList)
        for (const nbt::Tag one : at.tag.elements()) tags.push_back(one);
    usize i, n, k = 0;
    yyjson_val* one;
    i64 total = 0;
    yyjson_arr_foreach(at.json, i, n, one) {
        const nbt::Tag tag = yyjson_is_null(one) || k >= tags.size() ? nbt::Tag{} : tags[k++];
        std::string wrong;
        Record in(r, one, tag, wrong);
        MobSpawns::Spawner its;
        its.type = in.entry("type", "entity_type");
        its.weight = in.whole("weight", 0);
        if (in.good()) read_int_provider(r, in, "count", wrong, its.count);
        if (!in.good()) {
            left_out("Spawn data: " + wrong);
            continue;
        }
        // "type.getCategory() == MobCategory.MISC ? EntityTypes.PIG : type"
        if (sp::kTypes[its.type].category == sp::kMisc) its.type = proto::entity_type::kPig;
        total += its.weight;
        out.push_back(std::move(its));
    }
    return total <= INT32_MAX || (why = "Sum of weights must be <= 2147483647", false);
}

u32 read_rgb(Record& in, std::string_view key) { return colour(in, key, false, false); }

AttributeMap read_attributes(const Reading& r, Record& in, std::string_view key, AttributesOf whose, const LeftOut& left_out) {
    AttributeMap out;
    if (!in.has(key)) return out;
    const Record::Both map = in.look(key);
    if (!Record::is_record(map.json)) return in.no("Not a map: " + std::string(key)), out;
    base::ByteBuf told;
    nbt::Writer(told).root(nbt::kCompound);
    std::string not_positional;
    const Record::Members said = Record::members_of(map, r.files.may());
    if (r.files.may().over()) return in.no(r.files.may().why()), out;
    for (const auto& [name, its] : said) {  // (one that is null is a value that no codec takes)
        proto::Identifier id;
        std::string full(name);
        if (proto::parse_identifier(full, id)) full = std::string(id.ns) + ":" + std::string(id.path);
        const auto at = std::ranges::find(env::kAttributes, full, &env::Attribute::name);
        if (at == std::end(env::kAttributes))
            return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: " + full), out;
        const u32 number = static_cast<u32>(at - std::begin(env::kAttributes));
        if (out.find(number)) return in.no("Duplicate entry for key: '" + full + "'"), out;
        AttributeWord& word_of = out.all.emplace_back();
        word_of.attribute = number;
        std::string why;
        bool unbound = false;
        if (!word(r, map, name, *at, at->told ? &told : nullptr, why, unbound, word_of, left_out)) {
            if (unbound) in.names_nothing();
            return in.no(std::move(why)), out;
        }
        if (!at->positional) not_positional += (not_positional.empty() ? "" : ", ") + full;
    }
    if (whose == AttributesOf::kABiome && !not_positional.empty())
        return in.no("The following attributes cannot be positional: [" + not_positional + "]"), out;
    nbt::Writer(told).end_compound();
    // ("Objects.equals(value, EMPTY)": it is not there where nothing is said, and it is an empty one where all of it is the
    // server's.)
    in.say(key, out.all.empty() ? std::span<const u8>() : std::span<const u8>(told.data, told.len));
    return out;
}

}  // namespace server::packs
