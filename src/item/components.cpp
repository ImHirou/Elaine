// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/components.hpp"

#include "item/codec.hpp"
#include "item/dialog.hpp"

#include <immintrin.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <random>
#include <utility>

#include "nbt/nbt.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "text/component.hpp"
#include "world/older.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ENTITIES_HPP

namespace item {

using proto::Reader;
namespace reg = proto::reg;
namespace sreg = proto::gen::static_registry;
namespace entity_type = proto::gen::entity_type;
namespace variant = proto::gen::variant;
namespace older = world::older;
using older::Kind;

namespace {

constexpr u32 kMaxString = 32767;  // ByteBufCodecs.STRING_UTF8: at most this many UTF-16 units, in at most 3x the bytes
// MobEffectInstance.Details nests through its "hidden effect"; vanilla's decoder recurses for as
// long as the stack lasts. Beacons and potions nest one level.
constexpr u32 kMaxEffectDepth = 8;
constexpr u32 kMaxBlockStateProperties = 16;  // the block with the most properties has 9

// Whose the numbers are of what a data pack may add to - enchantments, patterns, variants... -, in what is read and in what is
// written: those of this run; or, on one of the two sides, those that the world has given (proto/registries.hpp).
enum class Numbers : u8 { kOurs, kFromFile, kToFile };

// The re-encoded value: small appends to a buffer that keeps kSlack bytes writable past every reserve.
struct Out {
    base::ByteBuf& b;
    Known known = Known::kNothing;  // ...of what is being read
    Numbers numbers = Numbers::kOurs;
    const older::Numbers* old = nullptr;  // kFromFile: an older version wrote the file, and its numbers are these
    // What has just been read names something that is there no more: of a pack that has gone, in a file; one of the jar's that a
    // filter has taken, from a client, which is told of it all the same. It is read to its end, is nothing, and may have left
    // some bytes here: whoever reads several goes on without it.
    bool gone = false;
    void u8v(u8 v) {
        *b.reserve(1) = v;
        ++b.len;
    }
    void varint(u32 v) { b.commit(proto::put_varint(b.reserve(proto::kVarIntMaxBytes), v)); }
    void be32(u32 v) { b.commit(proto::put_be32(b.reserve(4), v)); }
    void bytes(std::span<const u8> s) { b.append(s.data(), s.size()); }
};

ALWAYS_INLINE i32 vint(Reader& in) { return static_cast<i32>(in.varint()); }

Verdict transcode(u32 type, Reader& in, Out& out);

// The element count of a collection or map: ByteBufCodecs.readCount, then a container made for
// min(count, 65536) elements - whose constructor throws for a negative count. Every element
// read here takes at least one byte, so a count beyond what is left is a short packet.
bool read_count(Reader& in, u32 max, u32& n) {
    const i32 c = vint(in);
    if (!in.ok || c < 0 || static_cast<u32>(c) > max || static_cast<u32>(c) > in.remaining()) return false;
    n = static_cast<u32>(c);
    return true;
}

// ---------------------------------------------------------------------------- value decoders
//
// One per StreamCodec shape. Each reads a value from `in` - the bytes the client said the value
// has - and writes what vanilla would write for the decoded value. A decoder that runs past the
// end leaves in.ok false, which the caller turns into kMalformed; bytes it does not read are
// dropped, as ByteBufCodecs.lengthPrefixed drops them.

// ByteBufCodecs.VAR_INT under ExtraCodecs.intRange(lo, hi) (or NON_NEGATIVE_INT / POSITIVE_INT).
Verdict t_int_range(Reader& in, Out& out, i32 lo, i32 hi) {
    const i32 v = vint(in);
    if (!in.ok || v < lo || v > hi) return Verdict::kMalformed;
    out.varint(static_cast<u32>(v));
    return Verdict::kOk;
}

Verdict t_varint(Reader& in, Out& out) {
    out.varint(in.varint());
    return Verdict::kOk;
}

Verdict t_bool(Reader& in, Out& out) {
    out.u8v(in.u8v() != 0);
    return Verdict::kOk;
}

// ByteBufCodecs.INT
Verdict t_int(Reader& in, Out& out) {
    out.be32(in.be32());
    return Verdict::kOk;
}

// ByteBufCodecs.idMapper over ByIdMap.continuous(..., ZERO): every id decodes, and one outside
// the enum is its first value - which is then what vanilla writes back.
Verdict t_enum(Reader& in, Out& out, u32 values) {
    const u32 id = in.varint();
    out.varint(id < values ? id : 0);
    return Verdict::kOk;
}

// ...over ByIdMap.continuous(..., CLAMP): an id outside is the nearest end.
Verdict t_enum_clamp(Reader& in, Out& out, i32 values) {
    out.varint(static_cast<u32>(std::clamp(vint(in), 0, values - 1)));
    return Verdict::kOk;
}
// ...over ByIdMap.continuous(..., WRAP): Mth.positiveModulo.
Verdict t_enum_wrap(Reader& in, Out& out, i32 values) {
    const i32 m = vint(in) % values;
    out.varint(static_cast<u32>(m < 0 ? m + values : m));
    return Verdict::kOk;
}
// ...over ByIdMap.sparse(..., default): the ids are the enum's own, and any other is `fallback`.
Verdict t_enum_sparse(Reader& in, Out& out, std::span<const variant::Named> values, u32 fallback) {
    const u32 id = in.varint();
    const bool known = std::any_of(values.begin(), values.end(), [&](const variant::Named& v) { return v.id == id; });
    out.varint(known ? id : fallback);
    return Verdict::kOk;
}

// ByteBufCodecs.FLOAT under ExtraCodecs.floatRange: the bounds are tested with Float.compareTo,
// for which NaN is above everything and -0.0 is below 0.0.
Verdict t_float_range(Reader& in, Out& out, float lo, float hi) {
    const u32 bits = in.be32();
    const float f = std::bit_cast<float>(bits);
    if (!in.ok || std::isnan(f) || f < lo || f > hi || (f == lo && std::signbit(f) && !std::signbit(lo)))
        return Verdict::kMalformed;
    out.be32(bits);
    return Verdict::kOk;
}

// What a file has as `number` of a registry of the program's own, by whichever version wrote it. One that is there no more is
// nothing (Out::gone; the number is then any), and what never was one is none of now either.
u32 number_here(Out& out, Kind kind, u32 number) {
    if (LIKELY(!out.old)) return number;
    const u32 now = out.old->now(kind, number);
    if (UNLIKELY(now == older::kGone && out.old->had(kind, number))) return out.gone = true, 0;
    return now;
}

// ByteBufCodecs.holderRegistry: an id into a registry; Registry.byIdOrThrow.
Verdict t_registry_id(Reader& in, Out& out, Kind kind, u32 size) {
    const u32 id = number_here(out, kind, in.varint());
    if (!in.ok || id >= size) return Verdict::kMalformed;
    out.varint(id);
    return Verdict::kOk;
}

// ...and an entry of a registry that a data pack may add to: `number` as it is to be written, `ahead` more than that. (A holder's
// is one more.) One that is there no more is nothing (Out::gone); what is no number of any is malformed.
Verdict t_entry(u32 number, Out& out, u32 registry, u32 ahead = 0) {
    const reg::Registry& r = reg::registries[registry];
    u32 its = number;
    if (UNLIKELY(out.numbers == Numbers::kToFile)) {
        its = reg::to_file(r, number);
    } else {
        const bool of_file = out.numbers == Numbers::kFromFile;
        if (UNLIKELY(of_file)) its = older::now(out.old, r, number);
        if (UNLIKELY(!reg::carried(r, its))) {
            if (number >= (of_file ? reg::kMostNumbers : r.count)) return Verdict::kMalformed;
            out.gone = true;
            return Verdict::kOk;
        }
    }
    out.varint(its + ahead);
    return Verdict::kOk;
}
Verdict t_registry_entry(Reader& in, Out& out, u32 registry) {
    const u32 number = in.varint();
    return in.ok ? t_entry(number, out, registry) : Verdict::kMalformed;
}

// ByteBufCodecs.holder(registry, directCodec): id + 1, or 0 and the value itself. The inline
// values of the registries used here (instruments, paintings, banner patterns) hold text
// components or free-form assets, which nothing here checks yet.
Verdict t_holder_reference(Reader& in, Out& out, u32 registry) {
    const u32 id = in.varint();
    if (!in.ok) return Verdict::kMalformed;
    if (id == 0) return Verdict::kUnsupported;
    return t_entry(id - 1, out, registry, 1);
}

// What stands from `behind` on is less than the count at `at` says, for some of it was gone: it is `n`.
void count_again(Out& out, u32 at, u32 behind, u32 n) {
    u8 count[16];  // (put_varint stores eight bytes, whatever the number's length)
    const u32 len = static_cast<u32>(proto::put_varint(count, n) - count);
    std::memmove(out.b.data + at + len, out.b.data + behind, out.b.len - behind);
    std::memcpy(out.b.data + at, count, len);
    out.b.len -= behind - at - len;
}
// A list of which some may be gone: its count - `ahead` more than that, as a holder set's is -, and one(), `n` times. (ListCodec
// keeps the elements that could be read, and the component is what they are.)
template <class One>
Verdict t_list_of_entries(Out& out, u32 n, u32 ahead, One&& one) {
    const bool gone_already =
        std::exchange(out.gone, false);  // (something ahead of the list, in a component that has more than it)
    const u32 at = out.b.len;
    out.varint(n + ahead);
    const u32 behind = out.b.len;
    u32 there = 0;
    for (u32 i = 0; i < n; ++i) {
        const u32 from = out.b.len;
        if (const Verdict v = one(); v != Verdict::kOk) return v;
        there += !out.gone;
        if (UNLIKELY(std::exchange(out.gone, false))) out.b.len = from;
    }
    if (UNLIKELY(there != n)) count_again(out, at, behind, there + ahead);
    out.gone = gone_already;
    return Verdict::kOk;
}

// How long a Java String these bytes make, in UTF-16 units - or -1 if they are not well-formed
// UTF-8. Vanilla decodes such bytes all the same, a U+FFFD for every fault, and so writes
// back other bytes than it read: not what this server keeps.
i32 utf16_length(std::span<const u8> s) { return proto::utf16_units({reinterpret_cast<const char*>(s.data()), s.size()}); }

// ByteBufCodecs.stringUtf8(max) (Utf8String.read): at most 3 * max bytes that decode to at most
// `max` UTF-16 units. STRING_UTF8 is max = 32767; nothing that long fits a patch anyway.
Verdict t_string(Reader& in, Out& out, u32 max = kMaxString) {
    const i32 n = vint(in);
    if (!in.ok || n < 0 || static_cast<u32>(n) > max * 3 || static_cast<u32>(n) > in.remaining()) return Verdict::kMalformed;
    const std::span<const u8> bytes = in.bytes(static_cast<u32>(n));
    const i32 units = utf16_length(bytes);
    if (units < 0) return Verdict::kUnsupported;
    if (static_cast<u32>(units) > max) return Verdict::kMalformed;
    if (static_cast<u32>(n) > kMaxString) return Verdict::kUnsupported;
    out.varint(static_cast<u32>(n));
    out.bytes(bytes);
    return Verdict::kOk;
}

// Identifier.STREAM_CODEC: a string through Identifier.parse, written back as "namespace:path".
Verdict t_identifier(Reader& in, Out& out) {
    const std::string_view s = in.str(kMaxString);
    proto::Identifier id;
    if (!in.ok || !proto::parse_identifier(s, id)) return Verdict::kMalformed;
    out.varint(static_cast<u32>(id.size()));
    out.b.commit(id.put(out.b.reserve(id.size())));
    return Verdict::kOk;
}

// MobEffectInstance.Details.STREAM_CODEC: amplifier, duration, ambient, show particles, show
// icon, then optionally the same again for the effect hidden beneath. The MobEffectInstance
// constructor clamps the amplifier to 0..255.
// The hidden effect of potion contents is read and not kept (`hidden_too`): a vanilla 26.3 server that is sent one there
// - by a client or in a command's tag - holds the effect without it from then on. One in what is eaten gives stays where
// it is. (tools/vanilla/component_probe.py, command_probe.py.)
Verdict t_effect_details(Reader& in, Out& out, bool hidden_too) {
    for (u32 depth = 0;; ++depth) {
        const u32 amplifier = static_cast<u32>(std::clamp(vint(in), 0, 255)), duration = in.varint();
        const bool ambient = in.u8v() != 0, particles = in.u8v() != 0, icon = in.u8v() != 0, hidden = in.u8v() != 0;
        if (!in.ok) return Verdict::kMalformed;
        if (depth == 0 || hidden_too) {
            out.varint(amplifier);
            out.varint(duration);
            out.u8v(ambient);
            out.u8v(particles);
            out.u8v(icon);
            out.u8v(hidden && hidden_too);
        }
        if (!hidden) return Verdict::kOk;
        if (depth == kMaxEffectDepth) return Verdict::kUnsupported;
    }
}

// MobEffectInstance.STREAM_CODEC
Verdict t_effect(Reader& in, Out& out, bool hidden_too) {
    if (const Verdict v = t_registry_id(in, out, Kind::kEffect, sreg::kMobEffectCount); v != Verdict::kOk) return v;
    return t_effect_details(in, out, hidden_too);
}

// PotionContents.STREAM_CODEC: optional potion, optional custom colour, custom effects, optional custom name.
Verdict t_potion_contents(Reader& in, Out& out) {
    const bool potion = in.u8v() != 0;
    out.u8v(potion);
    if (potion) {
        if (const Verdict v = t_registry_id(in, out, Kind::kPotion, sreg::kPotionCount); v != Verdict::kOk) return v;
    }
    const bool colour = in.u8v() != 0;
    out.u8v(colour);
    if (colour) out.be32(in.be32());
    u32 effects;
    if (!read_count(in, INT32_MAX, effects)) return Verdict::kMalformed;
    out.varint(effects);
    for (u32 i = 0; i < effects; ++i) {
        if (const Verdict v = t_effect(in, out, false); v != Verdict::kOk) return v;
    }
    const bool name = in.u8v() != 0;
    if (!in.ok) return Verdict::kMalformed;
    out.u8v(name);
    return name ? t_string(in, out) : Verdict::kOk;
}

// SuspiciousStewEffects.STREAM_CODEC: a list of (effect, duration).
Verdict t_stew_effects(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    out.varint(n);
    for (u32 i = 0; i < n; ++i) {
        if (const Verdict v = t_registry_id(in, out, Kind::kEffect, sreg::kMobEffectCount); v != Verdict::kOk) return v;
        out.varint(in.varint());
    }
    return Verdict::kOk;
}

// ItemEnchantments.STREAM_CODEC: a map enchantment -> level; the Codec wants levels of 1..255.
// A map: a key sent twice keeps its last value, and the order is nobody's - written by id.
Verdict t_enchantments(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    const reg::Registry& all = reg::registries[reg::enchantment::kRegistry];
    thread_local std::vector<u8> level;  // by enchantment
    level.assign(all.count, 0);
    for (u32 i = 0; i < n; ++i) {
        const u32 number = in.varint();
        const i32 lv = vint(in);
        if (!in.ok || lv < 1 || lv > 255) return Verdict::kMalformed;
        const bool of_file = out.numbers == Numbers::kFromFile;
        if (number >= (of_file ? reg::kMostNumbers : all.count)) return Verdict::kMalformed;
        const u32 id = of_file ? older::now(out.old, all, number) : number;
        // (BaseMapCodec keeps the entries that could be read: a stack loses the one that is there no more, and has the rest. In a
        // stack of our own one of the jar's that a filter has taken may stand - a constant names it -, and is written as it is.)
        if (UNLIKELY(!reg::carried(all, id)) && out.numbers != Numbers::kToFile) continue;
        level[id] = static_cast<u8>(lv);
    }
    out.varint(static_cast<u32>(std::count_if(level.begin(), level.end(), [](u8 l) { return l != 0; })));
    for (u32 id = 0; id < all.count; ++id) {
        if (!level[id]) continue;
        out.varint(out.numbers != Numbers::kToFile ? id : reg::to_file(all, id));
        out.varint(level[id]);
    }
    return Verdict::kOk;
}

// A set of component types (DataComponentType.STREAM_CODEC.apply(collection(ReferenceLinkedOpenHashSet::new))): it keeps the
// order they came in, each once.
Verdict t_component_set(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    bool hidden[component::kCount] = {};
    u8 order[component::kCount];
    u32 distinct = 0;
    for (u32 i = 0; i < n; ++i) {
        const u32 type = older::now(out.old, Kind::kComponent, in.varint());
        if (!in.ok || type >= component::kCount) return Verdict::kMalformed;
        if (!hidden[type]) order[distinct++] = static_cast<u8>(type);
        hidden[type] = true;
    }
    out.varint(distinct);
    for (u32 i = 0; i < distinct; ++i) out.varint(order[i]);
    return Verdict::kOk;
}

// TooltipDisplay.STREAM_CODEC: split_lines, hide_tooltip, then what it hides.
Verdict t_tooltip_display(Reader& in, Out& out) {
    t_bool(in, out);
    t_bool(in, out);
    return t_component_set(in, out);
}

// FireworkExplosion.STREAM_CODEC: shape, colours, fade colours, trail, twinkle.
Verdict t_firework_explosion(Reader& in, Out& out) {
    t_enum(in, out, 5);  // FireworkExplosion.Shape
    for (int list = 0; list < 2; ++list) {
        u32 n;
        if (!read_count(in, INT32_MAX, n) || n * 4ull > in.remaining()) return Verdict::kMalformed;
        out.varint(n);
        out.bytes(in.bytes(n * 4));
    }
    out.u8v(in.u8v() != 0);
    out.u8v(in.u8v() != 0);
    return Verdict::kOk;
}

// Fireworks.STREAM_CODEC: flight duration (an unsigned byte for the Codec), at most 256 explosions.
Verdict t_fireworks(Reader& in, Out& out) {
    const i32 flight = vint(in);
    if (!in.ok || flight > 255) return Verdict::kMalformed;
    if (flight < 0)
        return Verdict::kUnsupported;  // ExtraCodecs.UNSIGNED_BYTE lets a negative int through; nothing sane sends one
    out.varint(static_cast<u32>(flight));
    u32 n;
    if (!read_count(in, 256, n)) return Verdict::kMalformed;
    out.varint(n);
    for (u32 i = 0; i < n; ++i) {
        if (const Verdict v = t_firework_explosion(in, out); v != Verdict::kOk) return v;
    }
    return Verdict::kOk;
}

// BannerPatternLayers.STREAM_CODEC: a list of (pattern, colour), bottom layer first.
Verdict t_banner_patterns(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    return t_list_of_entries(out, n, 0, [&] {
        if (const Verdict v = t_holder_reference(in, out, reg::banner_pattern::kRegistry); v != Verdict::kOk) return v;
        t_enum(in, out, 16);  // DyeColor
        return Verdict::kOk;
    });
}

// BlockItemStateProperties.STREAM_CODEC: a map of property name -> value, both plain strings.
// A map: written sorted by name, a name sent twice keeps its last value.
Verdict t_block_state(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    struct Property {
        std::string_view name, value;
        u32 order;
    } props[kMaxBlockStateProperties];
    const auto string = [&](std::string_view& s) {
        const u32 len = in.varint();
        if (!in.ok || len > kMaxString * 3 || len > in.remaining()) return Verdict::kMalformed;
        if (len > kMaxString) return Verdict::kUnsupported;
        const auto bytes = in.bytes(len);
        if (utf16_length(bytes) < 0) return Verdict::kUnsupported;
        s = {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
        return Verdict::kOk;
    };
    Verdict verdict = Verdict::kOk;
    for (u32 i = 0; i < n; ++i) {
        std::string_view name, value;
        for (std::string_view* s : {&name, &value}) {
            const Verdict v = string(*s);
            if (v == Verdict::kMalformed) return v;
            if (v == Verdict::kUnsupported) verdict = v;
        }
        if (i < kMaxBlockStateProperties) props[i] = {name, value, i};
    }
    if (n > kMaxBlockStateProperties || verdict != Verdict::kOk) return Verdict::kUnsupported;
    std::sort(props, props + n,
              [](const Property& a, const Property& b) { return a.name != b.name ? a.name < b.name : a.order < b.order; });
    u32 distinct = 0;
    for (u32 i = 0; i < n; ++i) distinct += i + 1 == n || props[i].name != props[i + 1].name;
    out.varint(distinct);
    for (u32 i = 0; i < n; ++i) {
        if (i + 1 < n && props[i].name == props[i + 1].name) continue;
        for (const std::string_view s : {props[i].name, props[i].value}) {
            out.varint(static_cast<u32>(s.size()));
            out.bytes({reinterpret_cast<const u8*>(s.data()), s.size()});
        }
    }
    return Verdict::kOk;
}

// CustomModelData.STREAM_CODEC: four lists - floats, flags, strings, colours (ints).
Verdict t_custom_model_data(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n) || 4ull * n > in.remaining()) return Verdict::kMalformed;
    out.varint(n);
    out.bytes(in.bytes(4 * n));
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    out.varint(n);
    for (u32 i = 0; i < n; ++i) out.u8v(in.u8v() != 0);
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    out.varint(n);
    Verdict verdict = Verdict::kOk;
    for (u32 i = 0; i < n; ++i) {
        const Verdict v = t_string(in, out);
        if (v == Verdict::kMalformed) return v;
        if (v != Verdict::kOk) verdict = v;
    }
    if (!read_count(in, INT32_MAX, n) || 4ull * n > in.remaining()) return Verdict::kMalformed;
    out.varint(n);
    out.bytes(in.bytes(4 * n));
    return verdict;
}

}  // namespace

bool registry_has_tag(std::string_view registry, std::string_view tag) { return proto::tags().find(registry, tag) != nullptr; }

bool tag_holds(std::string_view registry, std::string_view tag, u32 id) {
    const proto::Tags::Tag* const t = proto::tags().find(registry, tag);
    return t && std::find(t->members.begin(), t->members.end(), id) != t->members.end();
}

namespace {

// ByteBufCodecs.holderSet: 0 and the name of a tag (which the registry `key` must have), or the number
// of entries + 1 and their ids - each by one(), of `size` there are.
template <class One>
Verdict t_holders(Reader& in, Out& out, std::string_view key, u32 size, One&& one) {
    const i32 count = vint(in) - 1;
    if (!in.ok) return Verdict::kMalformed;
    if (count == -1) {
        const std::string_view s = in.str(kMaxString);
        proto::Identifier id;
        if (!in.ok || !proto::parse_identifier(s, id)) return Verdict::kMalformed;
        std::string full(id.size(), '\0');
        id.put(reinterpret_cast<u8*>(full.data()));
        // (What a stack of ours names it keeps: a `/reload` may have taken the tag away since.)
        if (out.known != Known::kAll && !registry_has_tag(key, full)) {
            out.gone = out.numbers == Numbers::kFromFile;
            return out.gone ? Verdict::kOk : Verdict::kMalformed;
        }
        out.varint(0);
        out.varint(static_cast<u32>(full.size()));
        out.bytes({reinterpret_cast<const u8*>(full.data()), full.size()});
        return Verdict::kOk;
    }
    if (count < 0 || static_cast<u32>(count) > in.remaining()) return Verdict::kMalformed;
    // (More of them than there are is some of them twice, which vanilla keeps as they came, and nothing sane sends. Whoever asks
    // such a set goes through it.)
    if (static_cast<u32>(count) > size) return Verdict::kUnsupported;
    // (One is written by vanilla as the one it is, and no list: with that gone the set is - ExtraCodecs.compactListCodec)
    if (count == 1) {
        out.varint(2);
        return one();
    }
    return t_list_of_entries(out, static_cast<u32>(count), 1, one);
}
// ...of a registry that a data pack may add to, and of one of the program's own.
Verdict t_holder_set(Reader& in, Out& out, u32 registry) {
    const reg::Registry& r = reg::registries[registry];
    return t_holders(in, out, r.key, std::max(r.count, r.kept), [&] { return t_registry_entry(in, out, registry); });
}
Verdict t_holder_set(Reader& in, Out& out, std::string_view key, Kind kind, u32 size) {
    return t_holders(in, out, key, size, [&] { return t_registry_id(in, out, kind, size); });
}

// LodestoneTracker.STREAM_CODEC: an optional GlobalPos - the dimension's key, which is any
// identifier, and a block position as a long - and whether the compass is tracked.
Verdict t_lodestone_tracker(Reader& in, Out& out) {
    const bool target = in.u8v() != 0;
    out.u8v(target);
    if (target) {
        if (const Verdict v = t_identifier(in, out); v != Verdict::kOk) return v;
        out.bytes(in.bytes(8));
    }
    return t_bool(in, out);
}

// ByteBufCodecs.holder(SOUND_EVENT, SoundEvent.DIRECT_STREAM_CODEC): id + 1, or 0 and the event
// itself - the identifier of the sound and an optional range.
Verdict t_sound_event(Reader& in, Out& out) {
    u32 id = in.varint();
    if (!in.ok) return Verdict::kMalformed;
    if (UNLIKELY(out.old && id != 0)) {
        const u32 now = number_here(out, Kind::kSound, id - 1);
        if (now == older::kGone) return Verdict::kMalformed;
        id = now + 1;
    }
    out.varint(id);
    if (id != 0) return id - 1 < sreg::kSoundEventCount ? Verdict::kOk : Verdict::kMalformed;
    if (const Verdict v = t_identifier(in, out); v != Verdict::kOk) return v;
    const bool range = in.u8v() != 0;
    out.u8v(range);
    if (range) out.be32(in.be32());
    return Verdict::kOk;
}

// ExtraCodecs.POSITIVE_FLOAT: over nought, and the largest there is at the most (by Float.compareTo: no NaN).
Verdict t_positive_float(Reader& in, Out& out) {
    const u32 bits = in.be32();
    const float f = std::bit_cast<float>(bits);
    if (!in.ok || !(f > 0.0f) || f > FLT_MAX) return Verdict::kMalformed;
    out.be32(bits);
    return Verdict::kOk;
}

// ConsumeEffect.STREAM_CODEC: which it is (ByteBufCodecs.registry: Registry.byIdOrThrow) and what that one has.
Verdict t_consume_effect(Reader& in, Out& out) {
    const u32 type = in.varint();
    if (!in.ok) return Verdict::kMalformed;
    out.varint(type);
    switch (type) {
        case consume_effect::kApplyEffects: {  // the effects, and the chance of them: P Codec.floatRange(0, 1)
            u32 n;
            if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
            out.varint(n);
            for (u32 i = 0; i < n; ++i)
                if (const Verdict v = t_effect(in, out, true); v != Verdict::kOk) return v;
            return t_float_range(in, out, 0.0f, 1.0f);
        }
        case consume_effect::kRemoveEffects:
            return t_holder_set(in, out, "minecraft:mob_effect", Kind::kEffect, sreg::kMobEffectCount);
        case consume_effect::kClearAllEffects: return Verdict::kOk;
        case consume_effect::kTeleportRandomly: {  // how far (P POSITIVE_FLOAT), and whether its trail says which way
            const Verdict v = t_positive_float(in, out);
            return v == Verdict::kOk ? t_bool(in, out) : v;
        }
        case consume_effect::kPlaySound: return t_sound_event(in, out);
        default: return Verdict::kMalformed;
    }
}
Verdict t_consume_effects(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    if (n > kMostListedEffects) return Verdict::kUnsupported;
    const u32 at = out.b.len;
    return t_list_of_entries(out, n, 0, [&] {
        const Verdict v = t_consume_effect(in, out);
        return v == Verdict::kOk && out.b.len - at > kMostEffectBytes ? Verdict::kUnsupported : v;
    });
}

// FoodProperties.DIRECT_STREAM_CODEC: nutrition (P NON_NEGATIVE_INT), saturation (P FLOAT: any), whether it can always be eaten.
Verdict t_food(Reader& in, Out& out) {
    if (const Verdict v = t_int_range(in, out, 0, INT32_MAX); v != Verdict::kOk) return v;
    t_int(in, out);
    return t_bool(in, out);
}

// An optional value (ByteBufCodecs.optional): a flag, and the value where it is set. One that names what is there no more
// (Out::gone) is none, and takes nothing else with it - as of a tag (codec.cpp: maybe).
template <class Value>
Verdict t_optional(Reader& in, Out& out, Value&& value) {
    const bool there = in.u8v() != 0;
    if (!in.ok) return Verdict::kMalformed;
    const u32 at = out.b.len;
    out.u8v(there);
    if (!there) return Verdict::kOk;
    const bool gone_already = std::exchange(out.gone, false);
    const Verdict v = value();
    if (UNLIKELY(std::exchange(out.gone, gone_already))) {
        out.b.len = at;
        out.u8v(false);
    }
    return v;
}

// Optional<Holder<SoundEvent>>: SoundEvent.STREAM_CODEC.apply(ByteBufCodecs::optional)
Verdict t_optional_sound(Reader& in, Out& out) {
    return t_optional(in, out, [&] { return t_sound_event(in, out); });
}

// Consumable.STREAM_CODEC: the seconds it takes (P NON_NEGATIVE_FLOAT), how it is held, perhaps what it sounds like, whether it
// crumbles, and what it gives.
Verdict t_consumable(Reader& in, Out& out) {
    if (const Verdict v = t_float_range(in, out, 0.0f, FLT_MAX); v != Verdict::kOk) return v;
    t_enum(in, out, kUseAnimations);
    if (const Verdict v = t_optional_sound(in, out); v != Verdict::kOk) return v;
    t_bool(in, out);
    return t_consume_effects(in, out);
}

// Equippable.STREAM_CODEC: the slot by its id (an enumCodec: ZERO), perhaps the sound of putting it on, how it looks (a
// ResourceKey) and what is before its wearer's eyes, whom it is made for; dispensable, swappable, damageOnHurt, equipOnInteract,
// canBeSheared; perhaps the sound of shearing it off.
Verdict t_equippable(Reader& in, Out& out) {
    t_enum(in, out, proto::gen::equipment_slot::kCount);
    if (const Verdict v = t_optional_sound(in, out); v != Verdict::kOk) return v;
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_optional(in, out, [&] { return t_identifier(in, out); }); v != Verdict::kOk) return v;
    const auto wearers = [&] { return t_holder_set(in, out, "minecraft:entity_type", Kind::kEntityType, entity_type::kCount); };
    if (const Verdict v = t_optional(in, out, wearers); v != Verdict::kOk) return v;
    for (u32 i = 0; i < 5; ++i) t_bool(in, out);
    return t_optional_sound(in, out);
}

// Weapon.STREAM_CODEC: what a hit wears it by (P NON_NEGATIVE_INT), and for how many seconds one puts a shield down (P
// NON_NEGATIVE_FLOAT).
Verdict t_weapon(Reader& in, Out& out) {
    if (const Verdict v = t_int_range(in, out, 0, INT32_MAX); v != Verdict::kOk) return v;
    return t_float_range(in, out, 0.0f, FLT_MAX);
}

// AttackRange.STREAM_CODEC: the least and the most reach, a creative player's two (P floatRange(0, 64)), how much wider than it
// is a target counts (P 0 to 1), and what a mob has of all that (P 0 to 2).
Verdict t_attack_range(Reader& in, Out& out) {
    for (const float most : {64.0f, 64.0f, 64.0f, 64.0f, 1.0f, 2.0f})
        if (const Verdict v = t_float_range(in, out, 0.0f, most); v != Verdict::kOk) return v;
    return Verdict::kOk;
}

// PiercingWeapon.STREAM_CODEC: whether what it goes through is thrown back, and off what it rides; how a stab sounds, and one
// that hit.
Verdict t_piercing_weapon(Reader& in, Out& out) {
    t_bool(in, out);
    t_bool(in, out);
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_optional_sound(in, out); v != Verdict::kOk) return v;
    return Verdict::kOk;
}

// KineticWeapon.STREAM_CODEC: the ticks before it touches the same one again, and before it touches anybody (P NON_NEGATIVE_INT);
// what it takes to throw off a mount, to throw back, to hurt - each perhaps, a KineticWeapon.Condition: for how many ticks (P
// NON_NEGATIVE_INT), and two speeds (P FLOAT: any) -; how far it is held forward, what a speed is worth (any); two sounds.
Verdict t_kinetic_weapon(Reader& in, Out& out) {
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_int_range(in, out, 0, INT32_MAX); v != Verdict::kOk) return v;
    const auto condition = [&] {
        if (const Verdict v = t_int_range(in, out, 0, INT32_MAX); v != Verdict::kOk) return v;
        t_int(in, out);
        return t_int(in, out);
    };
    for (u32 i = 0; i < 3; ++i)
        if (const Verdict v = t_optional(in, out, condition); v != Verdict::kOk) return v;
    t_int(in, out);
    t_int(in, out);
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_optional_sound(in, out); v != Verdict::kOk) return v;
    return Verdict::kOk;
}

// BlocksAttacks.STREAM_CODEC: the seconds until it blocks and how long it is down for, times what the weapon says (P
// NON_NEGATIVE_FLOAT); the reductions - BlocksAttacks.DamageReduction: how far to the side (P POSITIVE_FLOAT), perhaps of which
// damage, what it takes off and which part (P FLOAT: any) -; what blocking wears it by (ItemDamageFunction: from which damage on,
// P NON_NEGATIVE_FLOAT, and two of any); perhaps what goes by it; how it sounds, and when it is put down.
Verdict t_blocks_attacks(Reader& in, Out& out) {
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_float_range(in, out, 0.0f, FLT_MAX); v != Verdict::kOk) return v;
    const auto damages = [&] { return t_holder_set(in, out, reg::damage_type::kRegistry); };
    u32 reductions;
    if (!read_count(in, INT32_MAX, reductions)) return Verdict::kMalformed;
    const u32 at = out.b.len;
    const Verdict each = t_list_of_entries(out, reductions, 0, [&] {
        if (const Verdict v = t_positive_float(in, out); v != Verdict::kOk) return v;
        if (const Verdict v = t_optional(in, out, damages); v != Verdict::kOk) return v;
        t_int(in, out);
        const Verdict v = t_int(in, out);
        return v == Verdict::kOk && out.b.len - at > kMostReductionBytes ? Verdict::kUnsupported : v;
    });
    if (each != Verdict::kOk) return each;
    if (const Verdict v = t_float_range(in, out, 0.0f, FLT_MAX); v != Verdict::kOk) return v;
    t_int(in, out);
    t_int(in, out);
    if (const Verdict v = t_optional(in, out, damages); v != Verdict::kOk) return v;
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_optional_sound(in, out); v != Verdict::kOk) return v;
    return Verdict::kOk;
}

// MobVisibility.STREAM_CODEC: whose eyes it is about, and over how much of their range they see (P floatRange(0, 10)).
Verdict t_mob_visibility(Reader& in, Out& out) {
    if (const Verdict v = t_holder_set(in, out, "minecraft:entity_type", Kind::kEntityType, entity_type::kCount);
        v != Verdict::kOk)
        return v;
    return t_float_range(in, out, 0.0f, 10.0f);
}

// UseEffects.STREAM_CODEC: whether who uses it can sprint, whether that is heard, and how fast he goes (P floatRange(0, 1)).
Verdict t_use_effects(Reader& in, Out& out) {
    t_bool(in, out);
    t_bool(in, out);
    return t_float_range(in, out, 0.0f, 1.0f);
}

// SwingAnimation.STREAM_CODEC: how the arm goes (an enumCodec: ZERO) and for how many ticks (P NON_NEGATIVE_INT).
Verdict t_swing_animation(Reader& in, Out& out) {
    t_enum(in, out, static_cast<u32>(std::size(kSwings)));
    return t_int_range(in, out, 0, INT32_MAX);
}

// ResolvableInt, ResolvableFloat (ByteBufCodecs.either): a number of four bytes - any -, or the name of one that is worked out
// where it is asked for (a ResourceKey: that there is one of that name nobody asks before).
Verdict t_resolvable(Reader& in, Out& out) {
    const bool constant = in.u8v() != 0;
    if (!in.ok) return Verdict::kMalformed;
    out.u8v(constant);
    return constant ? t_int(in, out) : t_identifier(in, out);
}

// UseCooldown.STREAM_CODEC: the seconds (P POSITIVE_FLOAT), and perhaps the group it shares them with.
Verdict t_use_cooldown(Reader& in, Out& out) {
    if (const Verdict v = t_positive_float(in, out); v != Verdict::kOk) return v;
    const u32 at = out.b.len;
    const Verdict v = t_optional(in, out, [&] { return t_identifier(in, out); });
    return v == Verdict::kOk && out.b.len - at > kMostGroupLetters ? Verdict::kUnsupported : v;
}

// Tool.STREAM_CODEC: the rules - Tool.Rule: the blocks it is for, perhaps a speed (P POSITIVE_FLOAT), perhaps whether they
// drop -, the speed of what no rule names (P FLOAT: any), what a block wears it by (P NON_NEGATIVE_INT), and whether who has
// everything breaks blocks with it.
Verdict t_tool(Reader& in, Out& out) {
    u32 rules;
    if (!read_count(in, INT32_MAX, rules)) return Verdict::kMalformed;
    const u32 at = out.b.len;
    const Verdict each = t_list_of_entries(out, rules, 0, [&] {
        if (const Verdict v = t_holder_set(in, out, "minecraft:block", Kind::kBlock, world::state::kBlockCount);
            v != Verdict::kOk)
            return v;
        if (const Verdict v = t_optional(in, out, [&] { return t_positive_float(in, out); }); v != Verdict::kOk) return v;
        const Verdict v = t_optional(in, out, [&] { return t_bool(in, out); });
        return v == Verdict::kOk && out.b.len - at > kMostToolBytes ? Verdict::kUnsupported : v;
    });
    if (each != Verdict::kOk) return each;
    t_int(in, out);
    if (const Verdict v = t_int_range(in, out, 0, INT32_MAX); v != Verdict::kOk) return v;
    return t_bool(in, out);
}

// ByteBufCodecs.GAME_PROFILE_PROPERTIES: at most 16 properties - a name (64), a value (32767),
// perhaps a signature (1024). Vanilla holds them in a multimap and writes that: the properties
// of one name together, the names in the order they first came.
Verdict t_properties(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, 16, n)) return Verdict::kMalformed;
    thread_local base::ByteBuf scratch;
    scratch.clear();
    Out to{scratch};
    struct Property {
        u32 at, len, name_len;  // in `scratch`: the whole of it, and how long its name is behind the length
    } props[16];
    Verdict verdict = Verdict::kOk;
    for (u32 i = 0; i < n; ++i) {
        const u32 at = scratch.len;
        Verdict v = t_string(in, to, 64);
        const u32 name_end = scratch.len;
        if (v != Verdict::kMalformed) v = std::max(v, t_string(in, to, 32767));
        if (v == Verdict::kMalformed) return v;
        const bool sig = in.u8v() != 0;
        if (!in.ok) return Verdict::kMalformed;
        to.u8v(sig);
        if (sig) v = std::max(v, t_string(in, to, 1024));
        if (v == Verdict::kMalformed) return v;
        verdict = std::max(verdict, v);
        props[i] = {at, scratch.len - at, name_end - at};
    }
    if (verdict != Verdict::kOk) return verdict;
    const auto name = [&](const Property& p) {
        return std::string_view(reinterpret_cast<const char*>(scratch.data) + p.at, p.name_len);
    };
    out.varint(n);
    bool written[16] = {};
    for (u32 i = 0; i < n; ++i) {
        for (u32 k = i; k < n; ++k) {
            if (written[k] || name(props[k]) != name(props[i])) continue;
            written[k] = true;
            out.bytes({scratch.data + props[k].at, props[k].len});
        }
    }
    return Verdict::kOk;
}

// ResolvableProfile.STREAM_CODEC: a whole game profile (id, name, properties) or a partial one
// (perhaps a name, perhaps an id, properties) - a flag says which - and a PlayerSkin.Patch:
// three optional textures and an optional model (slim or not).
Verdict t_profile(Reader& in, Out& out) {
    const bool whole = in.u8v() != 0;
    if (!in.ok) return Verdict::kMalformed;
    out.u8v(whole);
    Verdict verdict = Verdict::kOk;
    const auto name = [&] {
        const Verdict v = t_string(in, out, 16);  // ByteBufCodecs.PLAYER_NAME
        verdict = std::max(verdict, v);
        return v != Verdict::kMalformed;
    };
    if (whole) {
        out.bytes(in.bytes(16));  // UUIDUtil.STREAM_CODEC: two longs
        if (!in.ok || !name()) return Verdict::kMalformed;
    } else {
        const bool named = in.u8v() != 0;
        out.u8v(named);
        if (!in.ok || (named && !name())) return Verdict::kMalformed;
        const bool id = in.u8v() != 0;
        out.u8v(id);
        if (id) out.bytes(in.bytes(16));
        if (!in.ok) return Verdict::kMalformed;
    }
    const Verdict properties = t_properties(in, out);
    if (properties == Verdict::kMalformed) return properties;
    verdict = std::max(verdict, properties);
    for (u32 texture = 0; texture < 3; ++texture) {  // body, cape, elytra: ClientAsset.ResourceTexture, an identifier
        const bool present = in.u8v() != 0;
        if (!in.ok) return Verdict::kMalformed;
        out.u8v(present);
        if (!present) continue;
        if (const Verdict v = t_identifier(in, out); v != Verdict::kOk) return v;
    }
    const bool model = in.u8v() != 0;
    out.u8v(model);
    if (model) out.u8v(in.u8v() != 0);
    return in.ok ? verdict : Verdict::kMalformed;
}

// ---------------------------------------------------------------------------- stacks in stacks

// DataComponentPatch.STREAM_CODEC: a patch whose values follow their types without a length -
// the patch of a stack inside a component. Written as Patches::assemble writes one.
Verdict t_patch(Reader& in, Out& out) {
    thread_local base::ByteBuf scratch[kMaxPatchDepth];
    const i32 added = vint(in), removed = vint(in);
    if (!in.ok || added < 0 || removed < 0 || static_cast<u64>(added) + static_cast<u64>(removed) > in.remaining())
        return Verdict::kMalformed;
    if (added == 0 && removed == 0) {
        out.varint(0);
        out.varint(0);
        return Verdict::kOk;
    }
    if (patch_depth == kMaxPatchDepth) return Verdict::kUnsupported;
    Patches::Slot slot[component::kCount] = {};
    base::ByteBuf& values = scratch[patch_depth];
    values.clear();
    // (The values of a patch that a codec put together have each been through check_value: patch_wire_from.)
    Out to{values, out.known == Known::kNothing ? Known::kNothing : Known::kAll, out.numbers, out.old};
    for (i32 i = 0; i < added; ++i) {
        const u32 type = older::now(out.old, Kind::kComponent, in.varint());
        if (!in.ok || type >= component::kCount) return Verdict::kMalformed;
        const u32 at = values.len;
        const Verdict v = [&] {
            const InPatch deeper;
            return transcode(type, in, to);
        }();
        if (v == Verdict::kMalformed || !in.ok) return Verdict::kMalformed;
        // (What is behind a value that was not read cannot be found: there is no length.)
        if (v == Verdict::kUnsupported) return v;
        slot[type] = std::exchange(to.gone, false) ? Patches::Slot{} : Patches::Slot{1, at, values.len - at};
    }
    for (i32 i = 0; i < removed; ++i) {
        const u32 type = older::now(out.old, Kind::kComponent, in.varint());
        if (!in.ok || type >= component::kCount) return Verdict::kMalformed;
        slot[type] = {2, 0, 0};
    }
    u32 set = 0, gone = 0;
    for (u32 type = 0; type < component::kCount; ++type) {
        set += slot[type].state == 1;
        gone += slot[type].state == 2;
    }
    out.varint(set);
    out.varint(gone);
    for (u32 type = 0; type < component::kCount; ++type) {
        if (slot[type].state != 1) continue;
        out.varint(type);
        out.bytes({values.data + slot[type].off, slot[type].len});
    }
    for (u32 type = 0; type < component::kCount; ++type)
        if (slot[type].state == 2) out.varint(type);
    return Verdict::kOk;
}

// ItemStackTemplate.STREAM_CODEC: the item, the count, the patch. The constructor refuses air
// and a count of 0 - and what a client sends is then written with ItemStack.CODEC to see
// whether it can be (ItemStack.validatedStreamCodec), where the count of a template is
// intRange(1, 99) however deep it lies: a vanilla server puts the sender out for a hundred.
Verdict t_template(Reader& in, Out& out) {
    if (UNLIKELY(!another_stack())) return Verdict::kUnsupported;
    const u32 item = older::now(out.old, Kind::kItem, in.varint());
    const i32 count = vint(in);
    if (!in.ok || item >= proto::gen::item::kCount || item == proto::gen::item::kAir || count < 1 || count > 99)
        return Verdict::kMalformed;
    out.varint(item);
    out.varint(static_cast<u32>(count));
    return t_patch(in, out);
}

// A list of templates (BundleContents, ChargedProjectiles: ByteBufCodecs.list(max)), or of
// optional ones (ItemContainerContents: a flag before each).
Verdict t_templates(Reader& in, Out& out, u32 max, bool optional) {
    u32 n;
    if (!read_count(in, max, n)) return Verdict::kMalformed;
    out.varint(n);
    for (u32 i = 0; i < n; ++i) {
        if (optional) {
            const bool present = in.u8v() != 0;
            if (!in.ok) return Verdict::kMalformed;
            out.u8v(present);
            if (!present) continue;
        }
        if (const Verdict v = t_template(in, out); v != Verdict::kOk) return v;
    }
    return Verdict::kOk;
}

// PotDecorations.STREAM_CODEC: back, left, right, front - each an optional template.
Verdict t_pot_decorations(Reader& in, Out& out) {
    for (u32 side = 0; side < 4; ++side) {
        const bool present = in.u8v() != 0;
        if (!in.ok) return Verdict::kMalformed;
        out.u8v(present);
        if (!present) continue;
        if (const Verdict v = t_template(in, out); v != Verdict::kOk) return v;
    }
    return Verdict::kOk;
}

// ---------------------------------------------------------------------------- NBT and text
//
// What travels as a tag: custom data and the data of entities and block entities, which stay
// tags; text components, which a codec reads out of one (text/component.hpp).

// The tag being read. One at a time: a decoder is done with it before the next tag is parsed.
// One a level: a text component may show an item (a hover event) whose components are values
// again, read while the tag around them is still in use. (Those come out of a tag, by way of value_from_nbt, which counts how
// deep they lie: tag_component, text::transcode, patch_depth. Here they are a level or two.)
constexpr u32 kMaxTagLevels = 8;
struct TagLevel {
    static inline thread_local nbt::Doc docs[kMaxTagLevels];
    static inline thread_local u32 depth = 0;
    const bool ok = depth < kMaxTagLevels;
    nbt::Doc& doc = docs[ok ? depth : 0];
    TagLevel() { ++depth; }
    ~TagLevel() { --depth; }
    TagLevel(const TagLevel&) = delete;
};

// A value this much longer than a whole patch may be is not looked at: it could only shrink to
// fit by being mostly things vanilla drops, and it is the tick thread that would do the reading.
constexpr u32 kMaxTagInput = 2 * kMaxPatchBytes;

// ByteBufCodecs.TAG: one tag in the network form, under NbtAccounter.defaultQuota().
Verdict read_tag(Reader& in, TagLevel& level) {
    nbt::Doc& the_tag = level.doc;
    if (!level.ok || in.remaining() > kMaxTagInput) return Verdict::kUnsupported;
    const nbt::Error error = the_tag.parse({in.p, in.remaining()});
    if (error == nbt::Error::kTooBig) return Verdict::kUnsupported;  // counted a little high: see nbt::Error
    if (error != nbt::Error::kNone) return Verdict::kMalformed;
    in.p += the_tag.size();
    if (!the_tag.root()) return Verdict::kMalformed;  // TAG_End: "Expected non-null compound tag"
    // Names are compared and strings copied as bytes from here on, which is right for the bytes
    // Java writes and for no others.
    return the_tag.plain_strings() ? Verdict::kOk : Verdict::kUnsupported;
}
// A tag that has been written as it is kept (Known): to be measured - it may weigh no more than a client's either, for a client
// is to read it - and copied.
Verdict t_known_tag(Reader& in, Out& out) {
    TagLevel level;
    const u8* const tag = in.p;
    if (const Verdict v = read_tag(in, level); v != Verdict::kOk) return v;
    out.bytes({tag, in.p});
    return Verdict::kOk;
}

// ByteBufCodecs.COMPOUND_TAG: a tag that has to be a compound. Kept as vanilla would write the
// compound it loaded, except that its entries are in name order (nbt::Doc::write).
// `or_snbt`: custom_data, which has no StreamCodec of its own and goes as the tag its Codec
// makes (ByteBufCodecs.fromCodecWithRegistries(CustomData.CODEC)). That is the same compound -
// but the Codec also takes a string of SNBT in its place (TagParser.FLATTENED_CODEC), which no
// client sends and nothing here parses.
// `without`: an entry the class that holds the compound takes out of it.
Verdict t_compound(Reader& in, Out& out, bool or_snbt = false, std::string_view without = {}) {
    if (out.known == Known::kAll) return t_known_tag(in, out);
    TagLevel level;
    if (const Verdict v = read_tag(in, level); v != Verdict::kOk) return v;
    nbt::Doc& the_tag = level.doc;
    const nbt::Tag root = the_tag.root();
    if (or_snbt && root.type == nbt::kString) return Verdict::kUnsupported;
    if (root.type != nbt::kCompound) return Verdict::kMalformed;
    out.u8v(nbt::kCompound);
    the_tag.write(root, out.b, without);
    return Verdict::kOk;
}

// A tag in a file that an older version wrote, read by `read` as this version writes it (nbt/upgrade). `id`: what it is of, if it
// does not say.
template <class Read>
Verdict as_now(nbt::upgrade::What what, std::string_view id, Reader& in, Out& out, Read&& read) {
    const u8* const begins = in.p;
    {
        TagLevel level;
        if (const Verdict v = read_tag(in, level); v != Verdict::kOk) return v;
    }
    const std::span<const u8> tag{begins, in.p};
    base::ByteBuf now;
    const bool other = nbt::upgrade::in_bytes(what, id, tag, out.old->version(), now);
    Reader its(other ? std::span<const u8>{now.data, now.len} : tag);
    return read(its);
}

// AdventureModePredicate.STREAM_CODEC: block predicates (P a list that is not empty) - BlockPredicate: perhaps the blocks,
// perhaps what of their properties (StatePropertiesPredicate: each by its name, a value or the least and the most of it), perhaps
// a tag that is a part of the block entity's, and components (DataComponentMatchers): some as they are, and tests of some, which
// are not read. (A property or a component named twice: vanilla writes what it has read, by "Collectors.toMap(...)", which throws
// at the second - at whoever sent it, and in the client of whoever is sent it and clicks on it. What has no Codec is left out
// ahead of that.)
Verdict t_block_predicates(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n) || n == 0) return Verdict::kMalformed;
    const u32 at = out.b.len;
    out.varint(n);
    const auto text = [&] { return t_string(in, out); };
    std::vector<std::string_view> names;
    for (u32 i = 0; i < n; ++i) {
        if (const Verdict v = t_optional(
                in, out, [&] { return t_holder_set(in, out, "minecraft:block", Kind::kBlock, world::state::kBlockCount); });
            v != Verdict::kOk)
            return v;
        const auto properties = [&] {
            u32 count;
            if (!read_count(in, INT32_MAX, count)) return Verdict::kMalformed;
            out.varint(count);
            names.clear();
            for (u32 k = 0; k < count; ++k) {
                proto::Reader ahead = in;
                if (const Verdict v = text(); v != Verdict::kOk) return v;
                names.push_back(ahead.str(kMaxString * 3));
                const bool exact = in.u8v() != 0;  // ByteBufCodecs.either
                if (!in.ok) return Verdict::kMalformed;
                out.u8v(exact);
                for (u32 end = 0; end < (exact ? 1u : 2u); ++end)
                    if (const Verdict v = exact ? text() : t_optional(in, out, text); v != Verdict::kOk) return v;
                if (out.b.len - at > kMostPredicateBytes) return Verdict::kUnsupported;
            }
            std::sort(names.begin(), names.end());
            return std::adjacent_find(names.begin(), names.end()) == names.end() ? Verdict::kOk : Verdict::kMalformed;
        };
        if (const Verdict v = t_optional(in, out, properties); v != Verdict::kOk) return v;
        if (const Verdict v = t_optional(in, out, [&] { return t_compound(in, out); }); v != Verdict::kOk) return v;
        u32 components, tests;
        if (!read_count(in, INT32_MAX, components)) return Verdict::kMalformed;
        if (components != 0 && patch_depth == kMaxPatchDepth) return Verdict::kUnsupported;
        {
            const InPatch deeper;
            bool named[component::kCount] = {};
            const Verdict each = t_list_of_entries(out, components, 0, [&] {  // TypedDataComponent.STREAM_CODEC
                const u32 type = older::now(out.old, Kind::kComponent, in.varint());
                if (!in.ok || type >= component::kCount) return Verdict::kMalformed;
                if (!transient(type) && std::exchange(named[type], true)) return Verdict::kMalformed;
                out.varint(type);
                return transcode(type, in, out);
            });
            if (each != Verdict::kOk) return each;
        }
        if (!read_count(in, 64, tests)) return Verdict::kMalformed;
        if (tests != 0) return Verdict::kUnsupported;  // (DataComponentPredicate: a codec for each kind)
        out.varint(0);
        if (out.b.len - at > kMostPredicateBytes) return Verdict::kUnsupported;
    }
    return Verdict::kOk;
}

// TypedEntityData.streamCodec: the type's registry id, then the compound. The id goes through
// ByteBufCodecs.registry, which is Registry.byIdOrThrow - and the registry of entity types is a
// DefaultedRegistry: an id it does not have is not an error there but its default, the pig.
// (Block entity types have no default. Nor does holderRegistry ever give one: see t_registry_id.)
constexpr u32 kNoDefault = ~0u;
Verdict t_typed_data(Reader& in, Out& out, Kind kind, u32 types, u32 fallback) {
    u32 id = number_here(out, kind, in.varint());
    if (!in.ok || (id >= types && fallback == kNoDefault)) return Verdict::kMalformed;
    id = id < types ? id : fallback;
    out.varint(id);
    const auto compound = [&](Reader& tag) {
        return t_compound(tag, out, false, "id");  // TypedEntityData.stripId: the type is in front, and nowhere else
    };
    if (LIKELY(!out.old)) return compound(in);
    return kind == Kind::kEntityType
               ? as_now(nbt::upgrade::What::kEntity, entity_type::kNames[id], in, out, compound)
               : as_now(nbt::upgrade::What::kBlockEntity, world::block_entity_type_name(id), in, out, compound);
}

// Bees.STREAM_CODEC: a list of occupants - the entity as typed data, and two tick counts.
Verdict t_bees(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    out.varint(n);
    for (u32 i = 0; i < n; ++i) {
        if (const Verdict v = t_typed_data(in, out, Kind::kEntityType, entity_type::kCount, entity_type::kPig); v != Verdict::kOk)
            return v;
        out.varint(in.varint());
        out.varint(in.varint());
    }
    return Verdict::kOk;
}

// What is a tag says names, and those of a pack may be gone: what a file of ours has of that and its codec does not take is
// nothing, as what a number stands for is. (The tag has been read to its end.) Of a client it is malformed.
Verdict named_in(Out& out, Verdict v) {
    if (v != Verdict::kMalformed || out.numbers != Numbers::kFromFile) return v;
    out.gone = true;
    return Verdict::kOk;
}

// A component without a StreamCodec of its own travels as the tag its Codec writes
// (ByteBufCodecs.fromCodecWithRegistries): read by that Codec, kept as that Codec writes it
// again (item/codec.cpp).
Verdict t_codec_tag(u32 type, Reader& in, Out& out) {
    if (out.known != Known::kNothing) return t_known_tag(in, out);
    TagLevel level;
    if (const Verdict v = read_tag(in, level); v != Verdict::kOk) return v;
    return named_in(out, tag_component(type, level.doc.root(), out.b, out.numbers == Numbers::kFromFile));
}

// ComponentSerialization.STREAM_CODEC: a tag, read by the component codec and written by it. Of a file, as much of it as can be
// read - or, `whole`, all of it or nothing.
Verdict t_text(Reader& in, Out& out, bool whole = false) {
    if (out.known != Known::kNothing) return t_known_tag(in, out);
    const bool partial = out.numbers == Numbers::kFromFile && !whole;
    const auto read = [&](Reader& tag) {
        TagLevel level;
        if (const Verdict v = read_tag(tag, level); v != Verdict::kOk) return v;
        switch (text::transcode(level.doc.root(), out.b, partial)) {
            case text::Result::kOk: return Verdict::kOk;
            case text::Result::kInvalid: return named_in(out, Verdict::kMalformed);
            default: return Verdict::kUnsupported;
        }
    };
    return LIKELY(!out.old) ? read(in) : as_now(nbt::upgrade::What::kText, {}, in, out, read);
}

// ItemAttributeModifiers.STREAM_CODEC: of each an attribute, AttributeModifier (id, amount, operation), the slots it is for
// (EquipmentSlotGroup), and how it is shown (Display: as it is, not at all, or as a text).
Verdict t_attribute_modifiers(Reader& in, Out& out) {
    u32 n;
    if (!read_count(in, INT32_MAX, n)) return Verdict::kMalformed;
    const Verdict each = t_list_of_entries(out, n, 0, [&] {
        if (const Verdict v = t_registry_id(in, out, Kind::kAttribute, proto::gen::attribute::kCount); v != Verdict::kOk)
            return v;
        if (const Verdict v = t_identifier(in, out); v != Verdict::kOk) return v;
        if (!in.need(8)) return Verdict::kMalformed;
        out.bytes(in.bytes(8));
        t_enum(in, out, 3);            // Operation
        t_enum(in, out, kSlotGroups);  // EquipmentSlotGroup
        const u32 before = out.b.len;
        t_enum(in, out, 3);  // Display.Type: default, hidden, override
        if (out.b.data[before] != 2) return Verdict::kOk;
        const bool gone_already = std::exchange(out.gone, false);
        const Verdict v = t_text(in, out);
        if (UNLIKELY(std::exchange(out.gone, gone_already))) {  // (a display need not be there: it is the default one)
            out.b.len = before;
            out.varint(0);
        }
        return v;
    });
    return each != Verdict::kOk || in.ok ? each : Verdict::kMalformed;
}

// ItemLore.STREAM_CODEC: at most 256 lines.
Verdict t_lore(Reader& in, Out& out) {
    u32 lines;
    if (!read_count(in, 256, lines)) return Verdict::kMalformed;
    return t_list_of_entries(out, lines, 0, [&] { return t_text(in, out); });
}

// Filterable.streamCodec: a value, and optionally the same again as a chat filter left it.
template <class Value>
Verdict t_filterable(Reader& in, Out& out, Value&& value) {
    if (const Verdict v = value(); v != Verdict::kOk) return v;
    return t_optional(in, out, value);
}

// WritableBookContent.STREAM_CODEC: at most 100 pages of at most 1024 characters.
Verdict t_writable_book(Reader& in, Out& out) {
    u32 pages;
    if (!read_count(in, 100, pages)) return Verdict::kMalformed;
    out.varint(pages);
    for (u32 i = 0; i < pages; ++i) {
        if (const Verdict v = t_filterable(in, out, [&] { return t_string(in, out, 1024); }); v != Verdict::kOk) return v;
    }
    return Verdict::kOk;
}

// WrittenBookContent.STREAM_CODEC: title (32 characters), author, generation, pages, resolved.
// The Codec wants a generation of 0 .. 3 (original .. tattered).
Verdict t_written_book(Reader& in, Out& out) {
    if (const Verdict v = t_filterable(in, out, [&] { return t_string(in, out, 32); }); v != Verdict::kOk) return v;
    if (const Verdict v = t_string(in, out); v != Verdict::kOk) return v;
    if (const Verdict v = t_int_range(in, out, 0, 3); v != Verdict::kOk) return v;
    u32 pages;
    if (!read_count(in, INT32_MAX, pages)) return Verdict::kMalformed;
    const auto page = [&] { return t_filterable(in, out, [&] { return t_text(in, out); }); };
    if (const Verdict v = t_list_of_entries(out, pages, 0, page); v != Verdict::kOk) return v;
    return t_bool(in, out);
}

// SignText.STREAM_CODEC: four lines, optionally the four as filtered, the dye, the glow.
// SignText.load takes missing filtered lines to be the lines, and filtered lines that equal
// the lines are not written (filteredMessagesForSerialization). Equal here means equal as
// written, which is what equal components are - but for the few that vanilla holds equal and
// writes differently (a colour by name and the same by number).
Verdict t_sign_text(Reader& in, Out& out) {
    const auto lines = [&](bool whole) {
        for (u32 i = 0; i < 4; ++i) {
            if (const Verdict v = t_text(in, out, whole); v != Verdict::kOk) return v;
        }
        return Verdict::kOk;
    };
    const u32 at = out.b.len;
    if (const Verdict v = lines(false); v != Verdict::kOk) return v;
    const u32 size = out.b.len - at;
    const bool filtered = in.u8v() != 0;
    if (!in.ok) return Verdict::kMalformed;
    out.u8v(filtered);
    if (filtered) {
        const u32 again = out.b.len;
        const bool gone_already = std::exchange(out.gone, false);
        if (const Verdict v = lines(true); v != Verdict::kOk) return v;
        // (lenientOptionalFieldOf: of a file, one of them with something wrong in it, and there are none)
        if (std::exchange(out.gone, gone_already) ||
            (out.b.len - again == size && std::memcmp(out.b.data + at, out.b.data + again, size) == 0)) {
            out.b.len = again;
            out.b.data[again - 1] = 0;
        }
    }
    t_enum(in, out, 16);  // DyeColor
    return t_bool(in, out);
}

// ---------------------------------------------------------------------------- as 26.3 laid it out
//
// What a file has of a component is what a client was sent of it by the version that wrote the file. These three have another
// form since 26.4: what is written is that of now.

// A sound that was always there, and may be absent now: one that was silence is.
Verdict t_sound_26_3(Reader& in, Out& out) {
    const u32 at = out.b.len;
    const bool gone_already = std::exchange(out.gone, false);
    out.u8v(true);
    const Verdict v = t_sound_event(in, out);
    if (std::exchange(out.gone, gone_already)) {
        out.b.len = at;
        out.u8v(false);
    }
    return v;
}
Verdict t_consumable_26_3(Reader& in, Out& out) {
    if (const Verdict v = t_float_range(in, out, 0.0f, FLT_MAX); v != Verdict::kOk) return v;
    t_enum(in, out, kUseAnimations);
    if (const Verdict v = t_sound_26_3(in, out); v != Verdict::kOk) return v;
    t_bool(in, out);
    return t_consume_effects(in, out);
}
Verdict t_equippable_26_3(Reader& in, Out& out) {
    t_enum(in, out, proto::gen::equipment_slot::kCount);
    if (const Verdict v = t_sound_26_3(in, out); v != Verdict::kOk) return v;
    for (u32 i = 0; i < 2; ++i)
        if (const Verdict v = t_optional(in, out, [&] { return t_identifier(in, out); }); v != Verdict::kOk) return v;
    const auto wearers = [&] { return t_holder_set(in, out, "minecraft:entity_type", Kind::kEntityType, entity_type::kCount); };
    if (const Verdict v = t_optional(in, out, wearers); v != Verdict::kOk) return v;
    for (u32 i = 0; i < 5; ++i) t_bool(in, out);
    return t_sound_26_3(in, out);
}
Verdict t_tooltip_display_26_3(Reader& in, Out& out) {
    out.u8v(true);  // split_lines, which nobody could say otherwise
    t_bool(in, out);
    return t_component_set(in, out);
}

// The components this server can vouch for, each by the codecs DataComponents registers for it
// (26.4): `P` the persistent Codec (value ranges), `N` the network StreamCodec (layout).
// What has only a Codec travels as the tag that makes (custom_data, map_decorations, lock, recipes, ...). What has no case here
// is kUnsupported until it has one.
Verdict transcode(u32 type, Reader& in, Out& out) {
    if (older::before(out.old, older::k26_4)) {
        switch (type) {
            case component::kConsumable: return t_consumable_26_3(in, out);
            case component::kEquippable: return t_equippable_26_3(in, out);
            case component::kTooltipDisplay: return t_tooltip_display_26_3(in, out);
            default: break;
        }
    }
    switch (type) {
        case component::kAttributeModifiers: return t_attribute_modifiers(in, out);
        case component::kCustomName:
        case component::kItemName: return t_text(in, out);  // P ComponentSerialization.CODEC, N the same as a tag
        case component::kLore: return t_lore(in, out);
        case component::kCustomData: return t_compound(in, out, true);  // P CustomData.CODEC, and no N
        case component::kBucketEntityData: return t_compound(in, out);  // N CustomData.STREAM_CODEC
        case component::kEntityData: return t_typed_data(in, out, Kind::kEntityType, entity_type::kCount, entity_type::kPig);
        case component::kBlockEntityData:
            return t_typed_data(in, out, Kind::kBlockEntityType, sreg::kBlockEntityTypeCount, kNoDefault);
        case component::kWritableBookContent: return t_writable_book(in, out);
        case component::kWrittenBookContent: return t_written_book(in, out);
        case component::kSignTextFront:
        case component::kSignTextBack: return t_sign_text(in, out);
        case component::kMaxStackSize: return t_int_range(in, out, 1, 99);         // P intRange(1, 99), N VAR_INT
        case component::kMaxDamage: return t_int_range(in, out, 1, INT32_MAX);     // P POSITIVE_INT
        case component::kDamage: return t_int_range(in, out, 0, INT32_MAX);        // P NON_NEGATIVE_INT
        case component::kRepairCost: return t_int_range(in, out, 0, INT32_MAX);    // P NON_NEGATIVE_INT
        case component::kEnchantable: return t_int_range(in, out, 1, INT32_MAX);   // N VAR_INT; "value > 0" or it throws
        case component::kVillagerFood: return t_int_range(in, out, 1, INT32_MAX);  // P POSITIVE_INT, N VAR_INT
        case component::kFood: return t_food(in, out);
        case component::kConsumable: return t_consumable(in, out);
        case component::kUseRemainder: return t_template(in, out);  // UseRemainder.STREAM_CODEC: a template and nothing else
        case component::kEquippable: return t_equippable(in, out);
        case component::kTool: return t_tool(in, out);
        // DamageType.STREAM_CODEC: ByteBufCodecs.holderRegistry
        case component::kDamageType: return t_registry_entry(in, out, reg::damage_type::kRegistry);
        case component::kAttackRange: return t_attack_range(in, out);
        case component::kPiercingWeapon: return t_piercing_weapon(in, out);
        case component::kKineticWeapon: return t_kinetic_weapon(in, out);
        case component::kBlocksAttacks: return t_blocks_attacks(in, out);
        case component::kDeathProtection: return t_consume_effects(in, out);  // DeathProtection.STREAM_CODEC
        case component::kRepairable: return t_holder_set(in, out, "minecraft:item", Kind::kItem, proto::gen::item::kCount);
        case component::kMobVisibility: return t_mob_visibility(in, out);
        case component::kUseEffects: return t_use_effects(in, out);
        case component::kAttackAnimation:
        case component::kInteractAnimation: return t_swing_animation(in, out);
        case component::kCompostable: return t_resolvable(in, out);  // Compostable.STREAM_CODEC
        case component::kBrewingFuel:  // BrewingFuel.STREAM_CODEC: for how many brews it is good, and how fast they are
        case component::kCookingFuel:  // CookingFuel.STREAM_CODEC: how long it burns, and how fast it cooks by that
            if (const Verdict v = t_resolvable(in, out); v != Verdict::kOk) return v;
            return t_resolvable(in, out);
        case component::kCanBreak:
        case component::kCanPlaceOn: return t_block_predicates(in, out);
        // BlockTransformer.STREAM_CODEC: ByteBufCodecs.holderRegistry
        case component::kBlockTransformer: return t_registry_entry(in, out, reg::block_transformer::kRegistry);
        case component::kWeapon: return t_weapon(in, out);
        case component::kUseCooldown: return t_use_cooldown(in, out);
        case component::kDamageResistant: return t_holder_set(in, out, reg::damage_type::kRegistry);
        case component::kOminousBottleAmplifier: return t_int_range(in, out, 0, 4);  // P intRange(0, 4)
        case component::kMapId: return t_varint(in, out);                            // P INT, N VAR_INT
        case component::kUnbreakable:
        case component::kGlider:
        case component::kWaxed: return Verdict::kOk;  // Unit: no bytes
        case component::kEnchantmentGlintOverride: return t_bool(in, out);
        case component::kMinimumAttackCharge: return t_float_range(in, out, 0.0f, 1.0f);     // P floatRange(0, 1)
        case component::kPotionDurationScale: return t_float_range(in, out, 0.0f, FLT_MAX);  // P NON_NEGATIVE_FLOAT
        case component::kDyedColor: return t_int(in, out);                                   // N INT; P takes any int
        case component::kRarity: return t_enum(in, out, 4);                                  // Rarity
        case component::kDye:
        case component::kBaseColor:
        case component::kWolfCollar:
        case component::kCatCollar:
        case component::kSheepColor:
        case component::kShulkerColor:
        case component::kTropicalFishBaseColor:
        case component::kTropicalFishPatternColor:
        case component::kCushionColor: return t_enum(in, out, 16);  // DyeColor
        case component::kItemModel:
        case component::kTooltipStyle:
        case component::kNoteBlockSound: return t_identifier(in, out);
        case component::kEnchantments:
        case component::kStoredEnchantments: return t_enchantments(in, out);
        case component::kTooltipDisplay: return t_tooltip_display(in, out);
        case component::kPotionContents: return t_potion_contents(in, out);
        case component::kSuspiciousStewEffects: return t_stew_effects(in, out);
        case component::kFireworkExplosion: return t_firework_explosion(in, out);
        case component::kFireworks: return t_fireworks(in, out);
        case component::kInstrument: return t_holder_reference(in, out, reg::instrument::kRegistry);
        case component::kPaintingVariant: return t_holder_reference(in, out, reg::painting_variant::kRegistry);
        case component::kJukeboxPlayable: return t_holder_reference(in, out, reg::jukebox_song::kRegistry);
        case component::kBannerPatterns: return t_banner_patterns(in, out);
        case component::kBlockState: return t_block_state(in, out);
        // ---- stacks in stacks
        case component::kContainer: return t_templates(in, out, 256, true);  // N list(256) of optional templates
        case component::kBundleContents: return t_templates(in, out, INT32_MAX, false);
        case component::kChargedProjectiles: return t_templates(in, out, 1024, false);  // N list(1024)
        case component::kSulfurCubeContent: return t_template(in, out);
        case component::kPotDecorations: return t_pot_decorations(in, out);
        case component::kBees: return t_bees(in, out);
        // ---- what a mob is: ids of registries (ByteBufCodecs.holderRegistry) and of enums
        case component::kVillagerVariant: return t_registry_id(in, out, Kind::kVillagerType, sreg::kVillagerTypeCount);
        case component::kWolfVariant: return t_registry_entry(in, out, reg::wolf_variant::kRegistry);
        case component::kWolfSoundVariant: return t_registry_entry(in, out, reg::wolf_sound_variant::kRegistry);
        case component::kPigVariant: return t_registry_entry(in, out, reg::pig_variant::kRegistry);
        case component::kPigSoundVariant: return t_registry_entry(in, out, reg::pig_sound_variant::kRegistry);
        case component::kCowVariant: return t_registry_entry(in, out, reg::cow_variant::kRegistry);
        case component::kCowSoundVariant: return t_registry_entry(in, out, reg::cow_sound_variant::kRegistry);
        case component::kChickenVariant: return t_registry_entry(in, out, reg::chicken_variant::kRegistry);
        case component::kChickenSoundVariant: return t_registry_entry(in, out, reg::chicken_sound_variant::kRegistry);
        case component::kZombieNautilusVariant: return t_registry_entry(in, out, reg::zombie_nautilus_variant::kRegistry);
        case component::kFrogVariant: return t_registry_entry(in, out, reg::frog_variant::kRegistry);
        case component::kCatVariant: return t_registry_entry(in, out, reg::cat_variant::kRegistry);
        case component::kCatSoundVariant: return t_registry_entry(in, out, reg::cat_sound_variant::kRegistry);
        case component::kProvidesPotteryPattern: return t_registry_entry(in, out, reg::decorated_pot_pattern::kRegistry);
        case component::kFoxVariant: return t_enum(in, out, std::size(variant::kFox));              // ZERO
        case component::kAxolotlVariant: return t_enum(in, out, std::size(variant::kAxolotl));      // ZERO
        case component::kSalmonSize: return t_enum_clamp(in, out, std::size(variant::kSalmon));     // CLAMP
        case component::kParrotVariant: return t_enum_clamp(in, out, std::size(variant::kParrot));  // CLAMP
        case component::kMooshroomVariant: return t_enum_clamp(in, out, std::size(variant::kMooshroom));
        case component::kLlamaVariant: return t_enum_clamp(in, out, std::size(variant::kLlama));
        case component::kHorseVariant: return t_enum_wrap(in, out, std::size(variant::kHorse));  // WRAP
        case component::kRabbitVariant: return t_enum_sparse(in, out, variant::kRabbit, 0);      // sparse, default BROWN
        case component::kTropicalFishPattern:
            return t_enum_sparse(in, out, variant::kTropicalFishPattern, 0);  // default KOB
        // ---- the rest of what is only data
        case component::kCustomModelData: return t_custom_model_data(in, out);
        case component::kCreativeSlotLock: return Verdict::kOk;          // N Unit, and no P
        case component::kAdditionalTradeCost: return t_varint(in, out);  // N VAR_INT, and no P
        case component::kMapPostProcessing: return t_enum(in, out, 2);   // N idMapper, ZERO; no P
        case component::kTrim: {  // N ArmorTrim: material, pattern - holders, an inline one is not read
            const Verdict v = t_holder_reference(in, out, reg::trim_material::kRegistry);
            return v == Verdict::kOk ? t_holder_reference(in, out, reg::trim_pattern::kRegistry) : v;
        }
        case component::kProvidesTrimMaterial: return t_holder_reference(in, out, reg::trim_material::kRegistry);
        case component::kProvidesBannerPatterns: return t_holder_set(in, out, reg::banner_pattern::kRegistry);
        case component::kLodestoneTracker: return t_lodestone_tracker(in, out);
        case component::kBreakSound: return t_sound_event(in, out);
        case component::kProfile: return t_profile(in, out);
        case component::kLock:                  // P LockCode (an ItemPredicate), and no N
        case component::kIntangibleProjectile:  // P Unit, and no N: as the tag {}
        case component::kMapDecorations:
        case component::kDebugStickState:
        case component::kRecipes:
        case component::kDispenseBehavior:                                  // P DispenseBehavior.CODEC
        case component::kContainerLoot: return t_codec_tag(type, in, out);  // P only
        default: return Verdict::kUnsupported;
    }
}

// Two words multiplied, and the halves of the product folded into one.
ALWAYS_INLINE u64 mix(u64 a, u64 b) {
    unsigned long long high;
    const u64 low = _mulx_u64(a, b, &high);
    return low ^ high;
}

}  // namespace

constinit thread_local Patches* t_patches = nullptr;

Patches::Patches() : slots_(1, nullptr), table_(64, 0) {
    std::random_device device;
    for (u64& k : key_) k = static_cast<u64>(device()) << 32 | device();
    // A store is there before any stack is: with the first, the text codec learns to read the
    // components of a stack that a hover event shows, and a dialog that a click opens. Once for the
    // process (a thread-safe static), not once a store: every game's thread makes one.
    [[maybe_unused]] static const bool hooked =
        (text::set_item_components(&hover_components), text::set_dialogs(&dialog_from_nbt), true);
}

Patches::~Patches() {
    for (const PatchId id : recipe_results_)
        if (id) release(id);  // (0: nobody has made that one here)
    // Every stack is gone by now; a patch still held is a reference somebody did not give back.
    DCHECK(live_ == 0);
    for (Patch* p : slots_) std::free(p);
}

Verdict Patches::read_untrusted(Reader& r, PatchId& out) { return read(r, out, false, nullptr); }
Verdict Patches::read_kept(Reader& r, PatchId& out, const older::Numbers* old) { return read(r, out, true, old); }

Verdict Patches::read(Reader& r, PatchId& out, bool of_file, const older::Numbers* old) {
    out = 0;
    const i32 added = vint(r), removed = vint(r);
    // An added entry is at least a type and a length, a removed one a type.
    if (!r.ok || added < 0 || removed < 0 || 2ull * static_cast<u32>(added) + static_cast<u32>(removed) > r.remaining())
        return Verdict::kMalformed;
    if (added == 0 && removed == 0) return Verdict::kOk;

    // Entries land in a map on vanilla's side: of two for one type the later wins, and a removal
    // (they are read after the values) beats a value.
    Slot slot[component::kCount] = {};
    Verdict verdict = Verdict::kOk;
    values_.clear();
    Out values{values_, Known::kNothing, of_file ? Numbers::kFromFile : Numbers::kOurs, old};
    for (i32 i = 0; i < added; ++i) {
        const u32 type = older::now(old, Kind::kComponent, r.varint()), len = r.varint();
        if (!r.ok || type >= component::kCount || len > r.remaining()) return Verdict::kMalformed;
        Reader in(r.bytes(len));
        if (values_.len > 2 * kMaxPatchBytes) {  // already far too big to keep: stop copying, keep walking
            verdict = Verdict::kUnsupported;
            continue;
        }
        const u32 at = values_.len;
        Verdict v = transcode(type, in, values);
        if (v == Verdict::kOk && !in.ok) v = Verdict::kMalformed;  // the value is longer than the client said
        if (v == Verdict::kMalformed) return v;
        // (DispatchedMapCodec, of the patch: it keeps the components that could be read.)
        if (v == Verdict::kUnsupported)
            verdict = v;
        else
            slot[type] = std::exchange(values.gone, false) ? Slot{} : Slot{1, at, values_.len - at};
    }
    for (i32 i = 0; i < removed; ++i) {
        const u32 type = older::now(old, Kind::kComponent, r.varint());
        if (!r.ok || type >= component::kCount) return Verdict::kMalformed;
        slot[type] = {2, 0, 0};
    }
    if (verdict != Verdict::kOk) return verdict;
    return assemble(slot, {values_.data, values_.len}, out);
}

Verdict Patches::assemble(const Slot* slot, std::span<const u8> values, PatchId& out) {
    out = 0;
    // DataComponentPatch.STREAM_CODEC: both counts, the added entries, the removed types. The
    // order within each is free on the wire; by type here, so that equal patches are equal bytes.
    Entry index[component::kCount];
    u32 n = 0, set = 0, removed = 0;
    for (u32 type = 0; type < component::kCount; ++type) {
        set += slot[type].state == 1;
        removed += slot[type].state == 2;
    }
    if (set + removed == 0) return Verdict::kOk;
    wire_.clear();
    Out wire{wire_};
    wire.varint(set);
    wire.varint(removed);
    for (u32 type = 0; type < component::kCount; ++type) {
        if (slot[type].state != 1) continue;
        wire.varint(type);
        index[n++] = {static_cast<u16>(type), false, wire_.len, slot[type].len};
        wire.bytes(values.subspan(slot[type].off, slot[type].len));
    }
    for (u32 type = 0; type < component::kCount; ++type) {
        if (slot[type].state != 2) continue;
        wire.varint(type);
        index[n++] = {static_cast<u16>(type), true, 0, 0};
    }
    if (wire_.len > kMaxPatchBytes) return Verdict::kUnsupported;
    out = intern({index, n}, {wire_.data, wire_.len});
    return Verdict::kOk;
}

void contained(u32 type, std::span<const u8> value, std::vector<Contained>& out, u32 most) {
    DCHECK(type == component::kContainer || type == component::kBundleContents || type == component::kChargedProjectiles ||
           type == component::kPotDecorations || type == component::kSulfurCubeContent);
    const bool sides = type == component::kPotDecorations;  // (no list: four of them, each there or not)
    base::ByteBuf skipped;                                  // a patch has no length: it is as long as reading it takes
    Out to{skipped, Known::kAll};
    Reader in(value);
    const u32 n = sides ? 4 : type == component::kSulfurCubeContent ? 1 : in.varint();  // (a cube's is one, and no list)
    for (u32 i = 0; i < n && in.ok && out.size() < most; ++i) {
        if ((type == component::kContainer || sides) && in.u8v() == 0) continue;
        if (UNLIKELY(!another_stack())) return;
        const u32 item = in.varint(), count = in.varint();
        const u8* const patch = in.p;
        skipped.clear();
        if (t_patch(in, to) != Verdict::kOk) return;
        out.push_back({i, item, count, {patch, static_cast<usize>(in.p - patch)}});
    }
}

Patches::Found find_nested(std::span<const u8> patch, u32 type) {
    base::ByteBuf skipped;
    Out to{skipped, Known::kAll};
    Reader in(patch);
    const u32 added = in.varint(), removed = in.varint();
    Patches::Found found;
    for (u32 i = 0; i < added && in.ok; ++i) {
        const u32 t = in.varint();
        const u8* const value = in.p;
        skipped.clear();
        if (transcode(t, in, to) != Verdict::kOk) return {};
        if (t == type) found = {Patches::State::kSet, {value, static_cast<usize>(in.p - value)}};
    }
    for (u32 i = 0; i < removed && in.ok; ++i)
        if (in.varint() == type) found = {Patches::State::kRemoved, {}};
    return found;
}

Verdict nested_patch(std::span<const u8> patch, PatchId& out) {
    out = 0;
    base::ByteBuf skipped;
    Out to{skipped, Known::kAll};
    Reader in(patch);
    const u32 added = in.varint(), removed = in.varint();
    PatchBuilder builder;
    for (u32 i = 0; i < added && in.ok; ++i) {
        const u32 type = in.varint();
        const u8* const value = in.p;
        skipped.clear();
        if (type >= component::kCount || transcode(type, in, to) != Verdict::kOk) return Verdict::kMalformed;
        builder.set(type, {value, static_cast<usize>(in.p - value)});
    }
    for (u32 i = 0; i < removed && in.ok; ++i) {
        const u32 type = in.varint();
        if (type >= component::kCount) return Verdict::kMalformed;
        builder.remove(type);
    }
    if (!in.ok) return Verdict::kMalformed;
    return builder.empty() ? Verdict::kOk : builder.build(out);
}

namespace {
Verdict value_into(u32 type, std::span<const u8> value, Out to) {
    if (type >= component::kCount) return Verdict::kMalformed;
    Reader in(value);
    const Verdict v = transcode(type, in, to);
    return v == Verdict::kOk && (!in.ok || to.gone) ? Verdict::kMalformed : v;
}
}  // namespace

Verdict check_value(u32 type, std::span<const u8> value, base::ByteBuf& out, Known known) {
    return value_into(type, value, Out{out, known});
}
Verdict value_from_file(u32 type, std::span<const u8> value, base::ByteBuf& out, const older::Numbers* old) {
    return value_into(type, value, Out{out, Known::kNothing, Numbers::kFromFile, old});
}

void value_to_file(u32 type, std::span<const u8> value, base::ByteBuf& out) {
    Reader in(value);
    Out to{out, Known::kAll, Numbers::kToFile};
    const u32 from = out.len;
    if (const Verdict v = transcode(type, in, to); UNLIKELY(v != Verdict::kOk || !in.ok)) {  // (it is a store's: this is not so)
        DCHECK(false);
        out.len = from;
        to.bytes(value);
    }
}

Verdict skip_value(u32 type, Reader& in) {
    if (type >= component::kCount) return Verdict::kMalformed;
    base::ByteBuf skipped;
    Out to{skipped, Known::kAll};
    const Verdict v = transcode(type, in, to);
    return v == Verdict::kOk && !in.ok ? Verdict::kMalformed : v;
}

PatchBuilder::PatchBuilder(PatchId base) {
    if (!base) return;
    for (const Patches::Entry& e : patches().entries(base)) {
        if (e.removed) {
            remove(e.type);
        } else {
            set(e.type, patches().wire(base).subspan(e.off, e.len));
        }
    }
}
void PatchBuilder::set(u32 type, std::span<const u8> value) {
    slots_[type] = {1, values_.len, static_cast<u32>(value.size())};
    values_.append(value.data(), value.size());
}
void PatchBuilder::remove(u32 type) { slots_[type] = {2, 0, 0}; }
void PatchBuilder::erase(u32 type) { slots_[type] = {}; }
bool PatchBuilder::empty() const {
    return std::all_of(std::begin(slots_), std::end(slots_), [](const Patches::Slot& s) { return s.state == 0; });
}
Verdict PatchBuilder::build(PatchId& out) { return patches().assemble(slots_, {values_.data, values_.len}, out); }

Patches::Found Patches::find_said(const Patch& p, u32 type) {
    for (const Entry& e : std::span<const Entry>(p.index(), p.entries)) {
        if (e.type != type) continue;
        return e.removed ? Found{State::kRemoved, {}} : Found{State::kSet, {p.wire() + e.off, e.len}};
    }
    return {};
}

// Sixteen bytes a step. By a key of the store's own: where a patch goes in the table is what a client writes, and with a
// hash that can be worked out beforehand it writes a thousand that all go to one place, each looked for past the others -
// by everybody whose stack changes.
u32 Patches::hash_of(std::span<const u8> wire) const {
    const u8* p = wire.data();
    usize n = wire.size();
    u64 h = key_[0] ^ n;
    for (; n > 16; n -= 16, p += 16) h = mix(load_le<u64>(p) ^ key_[1], load_le<u64>(p + 8) ^ h);
    u64 last[2] = {};  // the end, of sixteen bytes or fewer: with noughts, of which `wire.size()` above says how many
    copy_bytes(last, p, n);
    h = mix(last[0] ^ key_[1], last[1] ^ h);
    return static_cast<u32>(mix(h ^ key_[0], key_[1]));
}

PatchId Patches::intern(std::span<const Entry> index, std::span<const u8> wire) {
    const u32 hash = hash_of(wire);
    u32 mask = static_cast<u32>(table_.size()) - 1;
    for (u32 i = hash & mask; table_[i]; i = (i + 1) & mask) {
        Patch& p = *slots_[table_[i]];
        if (p.hash == hash && p.wire_len == wire.size() && std::memcmp(p.wire(), wire.data(), wire.size()) == 0) {
            ++p.refs;
            return table_[i];
        }
    }
    // A patch nobody holds yet: the one place that allocates, once per distinct patch.
    if ((live_ + 1) * 2 > table_.size()) {
        rehash(static_cast<u32>(table_.size()) * 2);
        mask = static_cast<u32>(table_.size()) - 1;
    }
    Patch* p = static_cast<Patch*>(std::malloc(sizeof(Patch) + index.size_bytes() + wire.size()));
    if (UNLIKELY(!p)) std::abort();
    *p = {1, hash, static_cast<u32>(wire.size()), static_cast<u32>(index.size())};
    std::copy(index.begin(), index.end(), p->index());
    for (const Entry& e : index) p->says[e.type >> 6] |= 1ull << (e.type & 63);
    p->tracks = std::any_of(index.begin(), index.end(), [](const Entry& e) { return e.type == component::kLodestoneTracker; });
    trackers_ += p->tracks;
    copy_bytes(p->wire(), wire.data(), wire.size());
    PatchId id;
    if (!free_.empty()) {
        id = free_.back();
        free_.pop_back();
        slots_[id] = p;
    } else {
        id = static_cast<PatchId>(slots_.size());
        slots_.push_back(p);
    }
    u32 i = hash & mask;
    while (table_[i]) i = (i + 1) & mask;
    table_[i] = id;
    ++live_;
    return id;
}

void Patches::drop(PatchId id) {
    Patch* p = slots_[id];
    const u32 mask = static_cast<u32>(table_.size()) - 1;
    u32 hole = p->hash & mask;
    while (table_[hole] != id) hole = (hole + 1) & mask;
    // Linear probing without tombstones: pull back every later entry of the run whose home
    // position is not after the hole.
    for (u32 j = (hole + 1) & mask; table_[j]; j = (j + 1) & mask) {
        const u32 home = slots_[table_[j]]->hash & mask;
        if (((j - home) & mask) >= ((j - hole) & mask)) {
            table_[hole] = table_[j];
            hole = j;
        }
    }
    table_[hole] = 0;
    trackers_ -= p->tracks;
    std::free(p);
    slots_[id] = nullptr;
    free_.push_back(id);
    --live_;
}

void Patches::rehash(u32 buckets) {
    std::vector<PatchId> fresh(buckets, 0);
    const u32 mask = buckets - 1;
    for (const PatchId id : table_) {
        if (!id) continue;
        u32 i = slots_[id]->hash & mask;
        while (fresh[i]) i = (i + 1) & mask;
        fresh[i] = id;
    }
    table_.swap(fresh);
}

}  // namespace item
