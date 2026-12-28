// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/attributes.hpp"

#include <yyjson.h>

#include <algorithm>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <optional>
#include <utility>

#include "base/buf.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "proto/packets.hpp"
#include "server/packs/json.hpp"
#include "server/save/particle_tags.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace {

namespace env = proto::gen::environment;
namespace sp = proto::gen::spawning;
namespace bed = proto::gen::bed_rule;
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
u32 colour(Record& in, std::string_view key, bool alpha, bool floats, float (*out)[4] = nullptr) {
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
        if (out) std::ranges::copy(of, *out);
    } else {
        return in.no("Not a color: " + std::string(key)), 0;
    }
    if (floats && out)  // vector3fFromRGB24, vector4fFromARGB32
        (*out)[0] = channel_of(argb, 16), (*out)[1] = channel_of(argb, 8), (*out)[2] = channel_of(argb, 0),
        (*out)[3] = channel_of(argb, 24);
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
        if (category == std::size(kCategories)) return in.no("Unknown element name: " + std::string(name)), out;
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

// The field `key`, which `read` reads, and as what a client would be told of it: two that say the same are the same.
template <class F>
void keep(const Reading& r, Record& in, std::string_view key, AttributeWord& out, F&& read) {
    read(in);
    if (!in.good()) return;
    base::ByteBuf said;
    nbt::Writer(said).root(nbt::kCompound);
    std::string why;
    {
        const Record::Both whole = in.itself();
        Record again(r, whole.json, whole.tag, why, &said);
        read(again);
    }
    nbt::Doc doc;
    if (doc.parse({said.data, said.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    auto thing = std::make_shared<AttributeThing>(out.thing ? *out.thing : AttributeThing{});
    if (const nbt::Tag its = doc.root().get(key)) {
        thing->said.push_back(static_cast<u8>(its.type));
        thing->said.insert(thing->said.end(), its.bytes().begin(), its.bytes().end());
    }
    out.thing = std::move(thing);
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
        case Kind::kRgbColor: colour(in, key, false, true, &out.colour); break;
        case Kind::kArgbColor: colour(in, key, true, true, &out.colour); break;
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
            in.within(key, [&](Record& rule) {
                const u32 sleep = rule.one_of("can_sleep", kBedRules), spawn = rule.one_of("can_set_spawn", kBedRules);
                const bool used = rule.flag_or("destroy_on_use", false), left = rule.flag_or("destroy_on_leave", false);
                keep(r, rule, "error_message", out, [](Record& its) { its.shown_text_or_none("error_message"); });
                out.whole =
                    static_cast<i32>(sleep | spawn << bed::kSpawnShift | (used ? bed::kDestroyOnUse : 0u) |
                                     (left ? bed::kDestroyOnLeave : 0u) | (rule.has("error_message") ? bed::kErrorMessage : 0u));
            });
            break;
        case Kind::kParticle: keep(r, in, key, out, [&](Record& its) { particle(its, key); }); break;
        case Kind::kAmbientParticles: {
            auto all = std::make_shared<AttributeThing>();
            in.each(key, [&](Record& one) {
                AttributeWord its;
                keep(r, one, "particle", its, [](Record& of_it) { particle(of_it, "particle"); });
                const float probability = one.number("probability", 0.0f, 1.0f);
                if (one.good()) all->particles.push_back({its.thing->said, probability});
            });
            out.thing = std::move(all);
            break;
        }
        case Kind::kBackgroundMusic:
            keep(r, in, key, out, [&](Record& of_it) {
                of_it.within(key, [](Record& its) {
                    for (const std::string_view when : {"default", "creative", "underwater"}) its.within_if_there(when, music);
                });
            });
            break;
        case Kind::kAmbientSounds:
            keep(r, in, key, out, [&](Record& of_it) {
                of_it.within(key, [](Record& its) {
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
        return in.within(key, [&](Record& its) {
            out.number = its.number("brightness", 0.0f, 1.0f), out.alpha = its.number("factor", 0.0f, 1.0f);
        });
    if (colour_of) {
        // ArgbModifier: ALPHA_BLEND of either, MULTIPLY of what has an alpha; RgbModifier: all else
        const bool alpha = out.op == Op::kAlphaBlend || (out.op == Op::kMultiply && of.kind == Kind::kArgbColor);
        colour(in, key, alpha, true, &out.colour);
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
    out = {.attribute = out.attribute};
    yyjson_val* const its = member(map.json, key);
    if (Record::is_record(its)) {
        std::string_view name = text_of(member(its, "modifier"));
        const bool is_op = attribute_op(out.attribute, name, out.op);
        const nbt::Tag inside = map.tag.type == nbt::kCompound ? map.tag.get(key) : nbt::Tag{};
        if (!yyjson_is_str(member(its, "modifier"))) {
            second = "Input does not contain a key [modifier]";
        } else if (name == kOps[0]) {
            if (read({its, inside}, "argument", second, [&](Record& in) { value(r, in, "argument", of, out, hears); }))
                return tell();
        } else if (!is_op) {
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

void read_attribute_value(const Reading& r, Record& in, std::string_view key, AttributeWord& word, const LeftOut& left_out) {
    value(r, in, key, env::kAttributes[word.attribute], word, left_out);
}
void read_attribute_argument(const Reading& r, Record& in, std::string_view key, AttributeWord& word, const LeftOut& left_out) {
    const env::Attribute& of = env::kAttributes[word.attribute];
    if (word.op == Op::kOverride) return value(r, in, key, of, word, left_out);
    argument(r, in, key, of, word, left_out);
}
bool attribute_op(u32 attribute, std::string_view name, AttributeOp& out) {
    const auto at = std::ranges::find(kOps, name);
    if (at == std::end(kOps)) return false;
    out = static_cast<Op>(at - std::begin(kOps));
    return out == Op::kOverride || (library(env::kAttributes[attribute].kind) & bit(out)) != 0;
}
std::string in_full(std::string_view name) {
    proto::Identifier id;
    return proto::parse_identifier(name, id) ? std::string(id.ns) + ":" + std::string(id.path) : std::string(name);
}
u32 attribute_named(std::string_view name) {
    proto::Identifier id;
    if (!proto::parse_identifier(name, id)) return ~0u;
    const auto at = std::ranges::find_if(env::kAttributes, [&](const env::Attribute& a) {
        return a.name.size() == id.ns.size() + 1 + id.path.size() && a.name.starts_with(id.ns) && a.name.ends_with(id.path);
    });
    return at != std::end(env::kAttributes) ? static_cast<u32>(at - std::begin(env::kAttributes)) : ~0u;
}

namespace {

// A tag as JSON, in which a yes or a no is no number: what these fields are is known.
void write_json(nbt::Tag tag, std::string_view key, std::string& out) {
    const auto text = [&out](std::string_view of) {
        out += '"';
        for (const char c : of) {
            if (c == '"' || c == '\\') out += '\\';
            if (static_cast<u8>(c) >= 0x20) {
                out += c;
            } else {
                char hex[8];
                std::snprintf(hex, sizeof hex, "\\u%04x", static_cast<unsigned>(static_cast<u8>(c)));
                out += hex;
            }
        }
        out += '"';
    };
    if (tag.type == nbt::kString) return text(nbt::to_utf8(tag.str()));
    if (tag.numeric()) {
        for (const std::string_view flag : {"destroy_on_use", "destroy_on_leave", "replace_current_music"})
            if (key == flag) return void(out += static_cast<u8>(tag.as_int()) != 0 ? "true" : "false");
        char number[40];
        if (tag.type == nbt::kFloat || tag.type == nbt::kDouble)
            std::snprintf(number, sizeof number, "%.17g", std::isfinite(tag.as_double()) ? tag.as_double() : 1e300);
        else
            std::snprintf(number, sizeof number, "%lld", static_cast<long long>(tag.as_long()));
        out += number;
        return;
    }
    bool first = true;
    const auto comma = [&] { out += first ? "" : ",", first = false; };
    if (tag.type == nbt::kCompound) {
        out += '{';
        const nbt::ByName kept(tag);
        for (const nbt::Tag e : tag.entries()) {
            if (!kept.kept(e)) continue;
            const std::string name = nbt::to_utf8(e.name());
            comma(), text(name), out += ':', write_json(e, name, out);
        }
        out += '}';
        return;
    }
    out += '[';
    for (const nbt::Tag e : tag.elements()) comma(), write_json(e, key, out);
    out += ']';
}

}  // namespace

bool read_attribute_tag(u32 attribute, nbt::Tag tag, AttributeWord& out, std::string& why) {
    const env::Attribute& of = env::kAttributes[attribute];
    out = {.attribute = attribute};
    if (of.kind == Kind::kBoolean || (of.kind == Kind::kTriState && tag.numeric())) {  // DynamicOps.getBooleanValue
        if (!tag.numeric()) return why = "Not a boolean: value", false;
        const bool its = static_cast<u8>(tag.as_int()) != 0;
        out.whole = of.kind == Kind::kBoolean ? its : !its;
        return true;
    }
    if (of.kind == Kind::kFloat || of.kind == Kind::kAngleDegrees) {
        if (!tag.numeric()) return why = "Not a number: value", false;
        out.number = tag.as_float();
        // (AttributeRange.validate: one that is no number goes through it)
        if ((out.number < of.least && of.least != -FLT_MAX) || (out.number > of.most && of.most != FLT_MAX))
            return why = "Value is out of the range of " + std::string(of.name), false;
        return true;
    }
    std::string text = "{\"value\":";
    write_json(tag, "value", text);
    text += '}';
    Json json;
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (!json.parse(text, why)) return false;
    nbt::Writer w(bytes);
    w.root(nbt::kCompound), w.put_raw("value", tag.type, tag.bytes()), w.end_compound();
    if (doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
        return why = "It lies too deep", false;
    // (A reading of nothing: its names are those of this run.)
    const Resources none(PackFiles::Texts{});
    const Numbers numbers;
    const Compilation no_lines;
    Problems problems(none);
    const Reading r{none, numbers, problems, no_lines};
    Record in(r, json.root(), doc.root(), why);
    value(r, in, "value", of, out, [](const std::string&) {});
    return in.good();
}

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
        const u32 number = attribute_named(name);
        if (number == ~0u)
            return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: " +
                         in_full(name)),
                   out;
        const env::Attribute* const at = &env::kAttributes[number];
        const std::string full(at->name);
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
