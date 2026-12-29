// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/codec.hpp"

#include <nmmintrin.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "item/dispense_behavior.hpp"
#include "item/tool.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "proto/static_data.hpp"
#include "text/component.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace item {

using nbt::Tag;
using proto::Reader;
namespace reg = proto::reg;
namespace sreg = proto::gen::static_registry;
namespace variant = proto::gen::variant;

namespace {

using Names = std::span<const std::string_view>;

// DyeColor, Rarity, FireworkExplosion.Shape: StringRepresentable, by ordinal.
constexpr std::string_view kOperations[] = {"add_value", "add_multiplied_base", "add_multiplied_total"};
constexpr std::string_view kDisplays[] = {"default", "hidden", "override"};  // ItemAttributeModifiers.Display.Type
constexpr std::string_view kDyes[] = {"white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                                      "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
constexpr std::string_view kRarities[] = {"common", "uncommon", "rare", "epic"};
constexpr std::string_view kFireworkShapes[] = {"small_ball", "large_ball", "star", "creeper", "burst"};
constexpr std::string_view kItemUseAnimations[kUseAnimations] = {
    "none", "eat", "drink", "block", "bow", "trident", "crossbow", "spyglass", "toot_horn", "brush", "bundle", "spear"};
constexpr std::string_view kConsumeEffects[] = {"minecraft:apply_effects", "minecraft:remove_effects",
                                                "minecraft:clear_all_effects", "minecraft:teleport_randomly",
                                                "minecraft:play_sound"};  // consume_effect::

// The value in the wire form, as it is put together from a tag.
struct Out {
    base::ByteBuf& b;
    // What cannot be read takes nothing else with it, at any depth (DataResult's partial value, which a saved tag is read with:
    // TagValueInput.read): an element is not in its list, an entry not in its map, and a field that a record may do without is
    // not there, or what it is where nothing is said. Else the whole is wrong.
    bool partial = false;
    void u8v(u8 v) {
        *b.reserve(1) = v;
        ++b.len;
    }
    void varint(u32 v) { b.commit(proto::put_varint(b.reserve(proto::kVarIntMaxBytes), v)); }
    void be32(u32 v) { b.commit(proto::put_be32(b.reserve(4), v)); }
    void bytes(std::span<const u8> s) { b.append(s.data(), s.size()); }
    void str(std::string_view s) {
        varint(static_cast<u32>(s.size()));
        b.append(s.data(), s.size());
    }
};

// Equippable's five yes or no, in the order they travel in, and what each is where it is left out.
constexpr std::pair<std::string_view, bool> kEquippableBits[] = {{"dispensable", true},
                                                                 {"swappable", true},
                                                                 {"damage_on_hurt", true},
                                                                 {"equip_on_interact", false},
                                                                 {"can_be_sheared", false}};
constexpr float kConsumeSeconds = 1.6f;  // Consumable.DEFAULT_CONSUME_SECONDS

constexpr Verdict kOk = Verdict::kOk, kBad = Verdict::kMalformed, kNotRead = Verdict::kUnsupported;

// ---------------------------------------------------------------------------- reading a tag as DataFixerUpper's codecs do

// Codec.INT, Codec.FLOAT: any number (NbtOps.getNumberValue), as Number.intValue() / floatValue().
bool as_int(Tag t, i32& v) {
    if (!t.numeric()) return false;
    v = t.as_int();
    return true;
}
bool as_float(Tag t, float& v) {
    if (!t.numeric()) return false;
    v = t.as_float() + 0.0f;  // (no tag has a -0.0: FloatTag.valueOf, DoubleTag.valueOf)
    return true;
}
// ...within a range (Codec.intRange, ExtraCodecs.floatRange): one beyond it is an error with nothing in its place, so of what is
// kept a field that has it is not there. (By Float.compareTo: a NaN is above all there is.)
template <i32 kLeast, i32 kMost = INT32_MAX>
bool as_int_of(Tag t, i32& v) {
    return as_int(t, v) && v >= kLeast && v <= kMost;
}
template <u32 kMost>
bool as_float_to(Tag t, float& v) {
    return as_float(t, v) && v >= 0.0f && v <= static_cast<float>(kMost);
}
bool as_amount(Tag t, float& v) { return as_float(t, v) && v >= 0.0f && v <= FLT_MAX; }   // NON_NEGATIVE_FLOAT
bool as_positive(Tag t, float& v) { return as_float(t, v) && v > 0.0f && v <= FLT_MAX; }  // POSITIVE_FLOAT
// Codec.BOOL: NbtOps.getBooleanValue - a number whose doubleValue() is not 0.
bool as_bool(Tag t, bool& v) {
    if (!t.numeric()) return false;
    v = t.as_bool();
    return true;
}
bool as_string(Tag t, std::string& v) {
    if (t.type != nbt::kString) return false;
    v = nbt::to_utf8(t.str());
    return true;
}
// Identifier.CODEC: a string through Identifier.read; as "namespace:path".
bool as_identifier(Tag t, std::string& v) {
    std::string s;
    proto::Identifier id;
    if (!as_string(t, s) || !proto::parse_identifier(s, id)) return false;
    v.assign(id.ns);
    v += ':';
    v += id.path;
    return true;
}
// A registry's entry by name (Registry.byNameCodec, a Holder by reference).
bool as_entry(Tag t, Names names, u32& id) {
    std::string name;
    if (!as_identifier(t, name)) return false;
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) return false;
    id = static_cast<u32>(it - names.begin());
    return true;
}
// ...and of one that data packs add to: what can be had - or, in what is kept, what something may carry
// (proto/registries.hpp): a mob's sword does not lose the enchantment in whose file there is a mistake today.
bool as_entry(std::string_view name, u32 registry, const Out& out, u32& id) {
    const reg::Registry& r = reg::registries[registry];
    id = out.partial ? reg::find_carried(r, name) : reg::find(r, name);
    return id != reg::kGone;
}
bool as_entry(Tag t, u32 registry, const Out& out, u32& id) {
    std::string name;
    return as_identifier(t, name) && as_entry(name, registry, out, id);
}
// StringRepresentable.fromEnum: the name, exactly.
bool as_enum(Tag t, Names names, u32& id) {
    std::string name;
    if (!as_string(t, name)) return false;
    const auto it = std::find(names.begin(), names.end(), name);
    if (it == names.end()) return false;
    id = static_cast<u32>(it - names.begin());
    return true;
}

// An optional field of a record: absent is `fallback`; present and wrong is the record's error - or, of what is kept, `fallback`
// too (OptionalFieldCodec: "setPartial(parsed.resultOrPartial())").
template <class T, class Read>
bool optional(const Out& out, Tag record, std::string_view key, T& v, T fallback, Read read) {
    v = fallback;
    const Tag field = record.get(key);
    if (!field || read(field, v)) return true;
    v = fallback;
    return out.partial;
}

// How many a list may have, and has to (Codec.listOf(min, max)).
struct Size {
    u32 least = 0, most = ~0u;
};
// What a list holds - ListCodec, and BaseMapCodec of a map's entries -, behind how many there are and `ahead` more: `one` puts
// one of them into the Out it is handed. Nothing is written where it is wrong.
template <class Tags, class One>
Verdict all_of(Tags&& tags, Out& out, One&& one, u32 ahead = 0, Size size = {}) {
    base::ByteBuf read;
    Out to{read, out.partial};
    u32 n = 0;
    for (const Tag t : tags) {
        if (n == size.most) {  // (of one that is too long, the first that there may be)
            if (!out.partial) return kBad;
            break;
        }
        const u32 at = read.len;
        if (const Verdict v = one(t, to); v == kOk)
            ++n;
        else if (v == kBad && out.partial)
            read.len = at;
        else
            return v;
    }
    if (n < size.least) return kBad;
    out.varint(n + ahead);
    out.bytes({read.data, read.len});
    return kOk;
}
// ...a field of a record that is an empty list where it is left out.
template <class One>
Verdict some_of(Tag field, Out& out, One&& one, Size size = {}) {
    if (field.collection()) return all_of(field.elements(), out, one, 0, size);
    if (field && !out.partial) return kBad;
    out.varint(0);
    return kOk;
}

// A field that need not be there and has no default (Codec.optionalFieldOf): whether it is, and it, by read(field, out).
template <class Read>
Verdict maybe(Tag field, Out& out, Read&& read) {
    const u32 at = out.b.len;
    out.u8v(static_cast<bool>(field));
    if (!field) return kOk;
    const Verdict v = read(field, out);
    if (v != kBad || !out.partial) return v;
    out.b.len = at;
    out.u8v(0);
    return kOk;
}

// ...what such a field, or a list, may have.
Verdict identifier_from(Tag t, Out& out) {
    std::string id;
    if (!as_identifier(t, id)) return kBad;
    out.str(id);
    return kOk;
}
Verdict bool_from(Tag t, Out& out) {
    bool v;
    if (!as_bool(t, v)) return kBad;
    out.u8v(v);
    return kOk;
}
Verdict int_from(Tag t, Out& out) {
    i32 v;
    if (!as_int(t, v)) return kBad;
    out.be32(static_cast<u32>(v));
    return kOk;
}
Verdict float_from(Tag t, Out& out) {
    float v;
    if (!as_float(t, v)) return kBad;
    out.be32(std::bit_cast<u32>(v));
    return kOk;
}
Verdict string_from(Tag t, Out& out) {
    std::string v;
    if (!as_string(t, v)) return kBad;
    out.str(v);
    return kOk;
}

// ComponentSerialization.CODEC over a tag: the tag vanilla writes for it.
Verdict text_from(Tag t, Out& out) {
    switch (text::transcode(t, out.b, out.partial)) {
        case text::Result::kOk: return kOk;
        case text::Result::kInvalid: return kBad;
        default: return kNotRead;
    }
}

// ---------------------------------------------------------------------------- writing a stored value as a tag

// One tag of a stored value: its type and its payload.
struct Stored {
    nbt::Type type;
    std::span<const u8> payload;
};
Stored take_tag(Reader& in) {
    nbt::Doc doc;
    doc.parse({in.p, in.remaining()}, nbt::Form::kNameless, nbt::kTrusted);
    const std::span<const u8> whole = in.bytes(std::max<u32>(doc.size(), 1));
    return {static_cast<nbt::Type>(whole[0]), whole.subspan(1)};
}
std::string_view take_str(Reader& in) { return in.str(~0u); }

// A tag says less than the Codec that wrote it: a boolean is a byte in it, a list of different
// things a list of wrappers. Who hashes a value as HashOps would (hash_payload, below) has to know
// the difference, so `to` writes for it - while this is set - what no tag has:
//   kRealByte    a byte that is one (Codec.BYTE); every other byte is a boolean (Codec.BOOL)
//   kPassedOn    on a type: a tag that is passed on as it is (Codec.PASSTHROUGH: custom_data, the
//                data of an entity) - all of its bytes are bytes
//   kMixedList   as a list's element type: every element comes with its type, none is wrapped
thread_local bool hash_form = false;
constexpr u8 kRealByte = 0x41, kMixedList = 0x42, kPassedOn = 0x80;

nbt::Type passed_on(nbt::Type t) { return hash_form ? static_cast<nbt::Type>(t | kPassedOn) : t; }
// ExtraCodecs.UNSIGNED_BYTE
void put_real_byte(nbt::Writer& w, std::string_view name, u32 v) {
    w.entry(hash_form ? static_cast<nbt::Type>(kRealByte) : nbt::kByte, name);
    w.put_byte(static_cast<i8>(v));
}

// A list of tags as ListTag.write writes it: of their one type, or - if they differ - of
// compounds, with what is not one wrapped as {"": x}. (A text component is never a compound
// that only holds a "", so none of them is taken for such a wrapper.)
void put_tags(nbt::Writer& w, std::string_view name, std::span<const Stored> tags) {
    nbt::Type of = nbt::kEnd;
    for (const Stored& t : tags) of = of == nbt::kEnd || of == t.type ? t.type : nbt::kCompound;
    if (hash_form) {
        w.begin_list(name, static_cast<nbt::Type>(kMixedList), static_cast<u32>(tags.size()));
        for (const Stored& t : tags) {
            w.put_byte(static_cast<i8>(t.type));
            w.put_raw(t.payload);
        }
        return;
    }
    w.begin_list(name, of, static_cast<u32>(tags.size()));
    for (const Stored& t : tags) {
        if (of == nbt::kCompound && t.type != nbt::kCompound) {
            w.entry(t.type, "");
            w.put_raw(t.payload);
            w.end_compound();
        } else {
            w.put_raw(t.payload);
        }
    }
}

// Codec.INT.listOf(): a list of ints (not an int array: only what is built as one is one).
void put_ints(nbt::Writer& w, std::string_view name, std::span<const i32> v) {
    w.begin_list(name, v.empty() ? nbt::kEnd : nbt::kInt, static_cast<u32>(v.size()));
    for (const i32 x : v) w.put_int(x);
}

// ---------------------------------------------------------------------------- one entry of a registry, one constant of an enum

// The components that are a Holder by name (RegistryCodecs.holder(registry): the entry's name
// in a tag, its id in a packet), of a registry that data packs add to: which. (A villager's type is of none.)
constexpr u32 kNoRegistry = ~0u;
u32 registry_of(u32 type) {
    switch (type) {
        case component::kWolfVariant: return reg::wolf_variant::kRegistry;
        case component::kWolfSoundVariant: return reg::wolf_sound_variant::kRegistry;
        case component::kPigVariant: return reg::pig_variant::kRegistry;
        case component::kPigSoundVariant: return reg::pig_sound_variant::kRegistry;
        case component::kCowVariant: return reg::cow_variant::kRegistry;
        case component::kCowSoundVariant: return reg::cow_sound_variant::kRegistry;
        case component::kChickenVariant: return reg::chicken_variant::kRegistry;
        case component::kChickenSoundVariant: return reg::chicken_sound_variant::kRegistry;
        case component::kZombieNautilusVariant: return reg::zombie_nautilus_variant::kRegistry;
        case component::kFrogVariant: return reg::frog_variant::kRegistry;
        case component::kCatVariant: return reg::cat_variant::kRegistry;
        case component::kCatSoundVariant: return reg::cat_sound_variant::kRegistry;
        case component::kProvidesPotteryPattern: return reg::decorated_pot_pattern::kRegistry;
        case component::kDamageType: return reg::damage_type::kRegistry;
        case component::kBlockTransformer: return reg::block_transformer::kRegistry;
        default: return kNoRegistry;
    }
}
// ...and those that are an enum (StringRepresentable.fromEnum: its name in a tag, its own id in a packet).
std::span<const variant::Named> enum_values(u32 type) {
    switch (type) {
        case component::kFoxVariant: return variant::kFox;
        case component::kSalmonSize: return variant::kSalmon;
        case component::kParrotVariant: return variant::kParrot;
        case component::kTropicalFishPattern: return variant::kTropicalFishPattern;
        case component::kMooshroomVariant: return variant::kMooshroom;
        case component::kRabbitVariant: return variant::kRabbit;
        case component::kHorseVariant: return variant::kHorse;
        case component::kLlamaVariant: return variant::kLlama;
        case component::kAxolotlVariant: return variant::kAxolotl;
        default: return {};
    }
}

Verdict from(u32 type, Tag t, Out& out);
void to(u32 type, Reader& in, nbt::Writer& w, std::string_view name);

// ---------------------------------------------------------------------------- stacks in stacks

// DataComponentPatch.CODEC into the form a patch has inside a component: counts, the values
// behind their types without a length, the types that are taken away.
Verdict patch_wire_from(Tag components, Out& out) {
    if (components.type != nbt::kCompound) {
        if (!out.partial) return kBad;
        out.varint(0);
        out.varint(0);
        return kOk;
    }
    if (patch_depth == kMaxPatchDepth && components.size() != 0) return kNotRead;  // (as t_patch of components.cpp)
    const InPatch deeper;
    Patches::Slot slot[component::kCount] = {};
    base::ByteBuf values;
    const nbt::ByName names(components);
    for (const Tag e : components.entries()) {
        if (!names.kept(e)) continue;  // a name twice: the last one counts
        const std::string key = nbt::to_utf8(e.name());
        const bool removed = key.starts_with('!');
        const u32 type = find_component(std::string_view(key).substr(removed));
        if (type == kNoComponent || transient(type)) {
            if (out.partial) continue;
            return kBad;
        }
        if (removed) {
            slot[type] = {2, 0, 0};
            continue;
        }
        const u32 at = values.len;
        const Verdict v = value_from_nbt(type, e, values, out.partial);
        if (v == kBad && out.partial) continue;
        if (v != kOk) return v;
        slot[type] = {1, at, values.len - at};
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
    return kOk;
}

// ...and back: the entries of such a patch into the compound that is open.
void patch_wire_to(Reader& in, nbt::Writer& w) {
    const u32 added = in.varint(), removed = in.varint();
    for (u32 i = 0; i < added; ++i) {
        const u32 type = in.varint();
        to(type, in, w, component::kNames[type]);
    }
    for (u32 i = 0; i < removed; ++i) {
        std::string key = "!";
        key += component::kNames[in.varint()];
        w.begin_compound(key);
        w.end_compound();
    }
}

// ItemStackTemplate.CODEC: {id, count, components} - an item that is not air, a count of 1..99
// that is 1 if left out - or, in its place, the name of the item alone.
Verdict template_from(Tag t, Out& out) {
    std::string name;
    if (t.type == nbt::kString) {
        if (!as_identifier(t, name)) return kBad;
        const u32 item = world::find_item(name);
        if (item == world::kNoId || item == 0) return kBad;
        out.varint(item);
        out.varint(1);
        out.varint(0);
        out.varint(0);
        return kOk;
    }
    if (t.type != nbt::kCompound || !as_identifier(t.get("id"), name)) return kBad;
    const u32 item = world::find_item(name);
    i32 count;
    if (item == world::kNoId || item == 0) return kBad;
    if (!optional(out, t, "count", count, 1, as_int_of<1, 99>)) return kBad;
    out.varint(item);
    out.varint(static_cast<u32>(count));
    if (const Tag components = t.get("components")) return patch_wire_from(components, out);
    out.varint(0);
    out.varint(0);
    return kOk;
}
// The entries of a template into the compound that is open: what is as a field's default is left out.
void template_to(Reader& in, nbt::Writer& w) {
    w.put_string("id", world::item_name(in.varint()));
    if (const i32 count = static_cast<i32>(in.varint()); count != 1) w.put_int("count", count);
    Reader ahead = in;
    if (ahead.varint() + ahead.varint() == 0) {
        in = ahead;
        return;
    }
    w.begin_compound("components");
    patch_wire_to(in, w);
    w.end_compound();
}

// A list of compounds whose number is known only once they are written.
struct ListOf {
    base::ByteBuf elements;
    nbt::Writer w{elements};
    u32 count = 0;
    void put(nbt::Writer& to, std::string_view name) {
        to.begin_list(name, count ? nbt::kCompound : nbt::kEnd, count);
        to.put_raw({elements.data, elements.len});
    }
};

// TypedEntityData.codec: a compound that names its type as "id".
Verdict typed_data_from(Tag t, Out& out, bool entity) {
    if (t.type != nbt::kCompound) return kBad;
    std::string name;
    if (!as_identifier(t.get("id"), name)) return kBad;
    const u32 id = entity ? world::find_entity_type(name) : world::find_block_entity_type(name);
    if (id == world::kNoId) return kBad;
    out.varint(id);
    out.u8v(nbt::kCompound);
    nbt::Writer w(out.b);
    for (const Tag e : t.entries())
        if (e.name() != "id") w.put_raw(e.name(), e.type, e.bytes());
    w.end_compound();
    return kOk;
}
// ...the entries of the tag, and its type put among them as "id", into the compound that is open.
void typed_data_to(Reader& in, nbt::Writer& w, bool entity) {
    const u32 id = in.varint();
    const Stored t = take_tag(in);
    w.put_raw(t.payload.first(t.payload.size() - 1));  // its entries, without the end
    w.put_string("id", entity ? world::entity_type_name(id) : world::block_entity_type_name(id));
}

// ---------------------------------------------------------------------------- a sound, a set of a registry's entries

// (By a table in the order of their names: a value may name a thousand of them.)
u32 find_sound(std::string_view name) {
    static const std::vector<u16> by_name = [] {
        std::vector<u16> ids(sreg::kSoundEventCount);
        for (u32 i = 0; i < ids.size(); ++i) ids[i] = static_cast<u16>(i);
        std::sort(ids.begin(), ids.end(), [](u16 a, u16 b) { return sreg::kSoundEventNames[a] < sreg::kSoundEventNames[b]; });
        return ids;
    }();
    const auto at = std::partition_point(by_name.begin(), by_name.end(), [&](u16 i) { return sreg::kSoundEventNames[i] < name; });
    return at != by_name.end() && sreg::kSoundEventNames[*at] == name ? *at : world::kNoId;
}
// SoundEvent.CODEC, a Holder<SoundEvent>: its name, or {sound_id, range}.
Verdict sound_from(Tag t, Out& out) {
    std::string sound;
    if (t.type == nbt::kCompound) {
        if (!as_identifier(t.get("sound_id"), sound)) return kBad;
        const Tag range = t.get("range");  // (lenient: a range that is no number is none)
        out.varint(0);
        out.str(sound);
        out.u8v(range.numeric());
        if (range.numeric()) out.be32(std::bit_cast<u32>(static_cast<float>(range.as_double())));
        return kOk;
    }
    if (!as_identifier(t, sound)) return kBad;
    const u32 id = find_sound(sound);
    if (id == world::kNoId) return kBad;
    out.varint(id + 1);
    return kOk;
}
// ...of a field that need not be there: none, where it is left out.
Verdict optional_sound_from(Tag record, std::string_view key, Out& out) {
    return maybe(record.get(key), out, [](Tag t, Out& to) { return sound_from(t, to); });
}
void sound_to(Reader& in, nbt::Writer& w, std::string_view name) {
    const u32 id = in.varint();
    if (id != 0) return w.put_string(name, sreg::kSoundEventNames[id - 1]);
    w.begin_compound(name);
    w.put_string("sound_id", take_str(in));
    if (in.u8v()) w.put_float("range", std::bit_cast<float>(in.be32()));
    w.end_compound();
}
void optional_sound_to(Reader& in, nbt::Writer& w, std::string_view key) {
    if (in.u8v()) sound_to(in, w, key);
}

// HolderSetCodec (RegistryCodecs.holderSet): "#tag", one name, or a list of names. `registry`: whose, by its key; `find`: an
// entry's id by its name in full, world::kNoId. (That there is such a tag check_value asks; of what is kept it is asked here, for
// one that is gone takes no more with it than what names it.)
template <class Find>
Verdict holders_from(Tag t, Out& out, std::string_view registry, Find find) {
    if (t.type == nbt::kString && t.str().starts_with('#')) {
        proto::Identifier id;
        const std::string tag = nbt::to_utf8(t.str()).substr(1);
        if (!proto::parse_identifier(tag, id)) return kBad;
        const std::string full = std::string(id.ns).append(":").append(id.path);
        if (out.partial && !registry_has_tag(registry, full)) return kBad;
        out.varint(0);
        out.str(full);
        return kOk;
    }
    const auto one = [&](Tag e, Out& to) {
        std::string name;
        const u32 id = as_identifier(e, name) ? find(std::string_view(name)) : world::kNoId;
        if (id == world::kNoId) return kBad;
        to.varint(id);
        return kOk;
    };
    if (t.type == nbt::kString) {
        out.varint(2);
        return one(t, out);
    }
    return t.collection() ? all_of(t.elements(), out, one, 1) : kBad;
}
// ...of a registry that data packs add to.
Verdict holders_from(Tag t, Out& out, u32 registry) {
    return holders_from(t, out, reg::registries[registry].key, [&](std::string_view name) {
        u32 id;
        return as_entry(name, registry, out, id) ? id : u32{world::kNoId};
    });
}
// ...and back: "#tag"; one name alone; else a list. `named`: an entry's name by its id.
template <class Named>
void holders_to(Reader& in, nbt::Writer& w, std::string_view name, Named named) {
    const u32 n = in.varint();
    if (n == 0) {
        std::string tag = "#";
        tag += take_str(in);
        w.put_string(name, tag);
    } else if (n == 2) {
        w.put_string(name, named(in.varint()));
    } else {
        w.begin_list(name, n > 1 ? nbt::kString : nbt::kEnd, n - 1);
        for (u32 i = 1; i < n; ++i) w.put_string(named(in.varint()));
    }
}
// An entry's id by its name, and its name by its id, of a registry that is a list of names.
auto find_in(Names names) {
    return [names](std::string_view name) {
        const auto it = std::find(names.begin(), names.end(), name);
        return it == names.end() ? world::kNoId : static_cast<u32>(it - names.begin());
    };
}
auto named_in(Names names) {
    return [names](u32 id) { return names[id]; };
}

// ---------------------------------------------------------------------------- a player's profile

// Codec.sizeLimitedString: a string of at most `max` UTF-16 units.
bool as_limited(Tag t, u32 max, std::string& v) {
    return t.type == nbt::kString && nbt::utf16_length(t.str()) <= max && as_string(t, v);
}
// ExtraCodecs.PLAYER_NAME: at most 16 characters, none of them a space, a control or beyond '~'.
bool as_player_name(Tag t, std::string& v) {
    return as_limited(t, 16, v) && std::all_of(v.begin(), v.end(), [](char c) { return c > 32 && c < 127; });
}
// UUIDUtil.CODEC: four ints, as an array or a list; into the two longs of the wire. (Of more, the first - and an error:
// Util.fixedSize.)
bool uuid_from(Tag t, Out& out) {
    if (!t.collection() || t.size() < 4 || (t.size() > 4 && !out.partial)) return false;
    u32 n = 0;
    for (const Tag e : t.elements()) {
        if (!e.numeric()) return false;
        if (n++ < 4) out.be32(static_cast<u32>(e.as_int()));
    }
    return true;
}
// Codec.sizeLimitedString(max), of a list or a record.
Verdict limited_from(Tag t, Out& out, u32 max) {
    std::string v;
    if (!as_limited(t, max, v)) return kBad;
    out.str(v);
    return kOk;
}
// ExtraCodecs.PROPERTY_MAP: a map of names to lists of values, or a list of {name, value, signature}. `whole`: nothing in it was
// wrong.
constexpr u32 kMostProperties = 16;
Verdict properties_from(Tag t, Out& out, bool& whole) {
    whole = true;
    base::ByteBuf list;
    Out to{list, out.partial};
    u32 n = 0;
    const auto wrong = [&] { return whole = false, out.partial; };
    if (t.type == nbt::kCompound) {  // (the order of a map that was read from a tag: that of its HashMap)
        std::vector<Tag> entries;
        nbt::map_order(t, entries);
        u32 names = 0;
        for (const Tag e : entries) {
            if (!e.collection()) {
                if (!wrong()) return kBad;
                continue;
            }
            ++names;
            const std::string name = nbt::to_utf8(e.name());
            for (const Tag value : e.elements()) {
                std::string v;
                if (!as_string(value, v)) {
                    if (!wrong()) return kBad;
                    continue;
                }
                to.str(name);
                to.str(v);
                to.u8v(0);
                ++n;
            }
        }
        if (names > kMostProperties) {  // (an error with nothing in its place)
            if (!wrong()) return kBad;
            n = list.len = 0;
        }
    } else if (t.collection()) {
        for (const Tag e : t.elements()) {
            if (n == kMostProperties) {
                if (!wrong()) return kBad;
                break;
            }
            const u32 at = list.len;
            const Verdict v = [&] {
                if (e.type != nbt::kCompound) return kBad;
                if (const Verdict name = limited_from(e.get("name"), to, 64); name != kOk) return name;
                if (const Verdict value = limited_from(e.get("value"), to, 32767); value != kOk) return value;
                const Tag signature = e.get("signature");
                std::string sig;
                const bool is = signature && as_limited(signature, 1024, sig);
                if (signature && !is && !wrong()) return kBad;
                to.u8v(is);
                if (is) to.str(sig);
                return kOk;
            }();
            if (v == kOk) {
                ++n;
                continue;
            }
            if (!wrong()) return v;
            list.len = at;
        }
    } else if (t && !wrong()) {
        return kBad;
    }
    if (n > kMostProperties) return kNotRead;  // more than a packet may carry (writeCount): vanilla takes it and cannot send it
    out.varint(n);
    out.bytes({list.data, list.len});
    return kOk;
}

// ResolvableProfile.CODEC: {id, name, properties} (a whole profile, if it has an id and a
// name) or any part of that, with the textures and the model of a skin beside it - or, in
// its place, a player's name alone.
Verdict profile_from(Tag t, Out& out) {
    std::string name;
    if (t.type == nbt::kString) {
        if (!as_player_name(t, name)) return kBad;
        out.u8v(0);  // a partial profile: a name, no id, no properties
        out.u8v(1);
        out.str(name);
        out.u8v(0);
        out.varint(0);
        for (u32 i = 0; i < 4; ++i) out.u8v(0);
        return kOk;
    }
    if (t.type != nbt::kCompound) return kBad;
    const Tag id = t.get("id"), named = t.get("name");
    if (named && !as_player_name(named, name)) return kBad;
    // (Codec.mapEither: of two that are both wrong the second - a part of a profile -, where both of them have a value: who has
    // an id and a name keeps them without the properties that are none.)
    const bool in_part = out.partial && id && named;
    base::ByteBuf uuid, properties;
    Out to_uuid{uuid, in_part}, to_properties{properties, in_part};
    bool right;
    if (id && !uuid_from(id, to_uuid)) return kBad;
    if (const Verdict v = properties_from(t.get("properties"), to_properties, right); v != kOk) return v;
    const bool whole = id && named && right && id.size() == 4;
    out.u8v(whole);
    if (whole) {
        out.bytes({uuid.data, uuid.len});
        out.str(name);
    } else {
        out.u8v(static_cast<bool>(named));
        if (named) out.str(name);
        out.u8v(static_cast<bool>(id));
        if (id) out.bytes({uuid.data, uuid.len});
    }
    out.bytes({properties.data, properties.len});
    for (const std::string_view key : {"texture", "cape", "elytra"})  // PlayerSkin.Patch
        if (const Verdict v = maybe(t.get(key), out, identifier_from); v != kOk) return v;
    return maybe(t.get("model"), out, [](Tag model, Out& to) {
        static constexpr std::string_view kModels[] = {"slim", "wide"};
        u32 kind;
        if (!as_enum(model, kModels, kind)) return kBad;
        to.u8v(kind == 0);
        return kOk;
    });
}

void profile_to(Reader& in, nbt::Writer& w) {
    const auto uuid = [&] {
        const i32 parts[4] = {static_cast<i32>(in.be32()), static_cast<i32>(in.be32()), static_cast<i32>(in.be32()),
                              static_cast<i32>(in.be32())};
        w.put_int_array("id", parts);
    };
    if (in.u8v()) {
        uuid();
        w.put_string("name", take_str(in));
    } else {
        if (in.u8v()) w.put_string("name", take_str(in));
        if (in.u8v()) uuid();
    }
    if (const u32 n = in.varint()) {  // lambda$static$53: always as the list
        w.begin_list("properties", nbt::kCompound, n);
        for (u32 i = 0; i < n; ++i) {
            w.put_string("name", take_str(in));
            w.put_string("value", take_str(in));
            if (in.u8v()) w.put_string("signature", take_str(in));
            w.end_compound();
        }
    }
    for (const std::string_view key : {"texture", "cape", "elytra"})
        if (in.u8v()) w.put_string(key, take_str(in));
    if (in.u8v()) w.put_string("model", in.u8v() ? "slim" : "wide");
}

// ---------------------------------------------------------------------------- components that are a tag on the wire too

// What was put together with a Writer, as vanilla writes the tag it made of it: every compound
// in the order of its HashMap.
Verdict finish_tag(const base::ByteBuf& built, base::ByteBuf& out) {
    nbt::Doc doc;
    if (doc.parse({built.data, built.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return kNotRead;
    *out.reserve(1) = doc.root().type;
    ++out.len;
    nbt::write_map_order(doc.root(), out);
    return kOk;
}

// Block.getStateDefinition().getProperty(name) != null
bool has_property(u32 block, std::string_view name) {
    for (u32 i = 0; i < world::block_property_count(block); ++i)
        if (world::block_property(block, i).name == name) return true;
    return false;
}

Verdict tag_component_built(u32 type, Tag t, nbt::Writer& w, bool partial) {
    switch (type) {
        case component::kIntangibleProjectile:  // Unit.CODEC: any map
            if (t.type != nbt::kCompound) return kBad;
            w.root(nbt::kCompound);
            w.end_compound();
            return kOk;
        case component::kRecipes: {  // Recipe.KEY_CODEC.listOf(): the keys of recipes, which are any identifiers
            if (!t.collection()) return kBad;
            std::vector<std::string> keys;
            for (const Tag key : t.elements())
                if (std::string name; as_identifier(key, name))
                    keys.push_back(std::move(name));
                else if (!partial)
                    return kBad;
            w.root(nbt::kList);
            w.begin_list(keys.empty() ? nbt::kEnd : nbt::kString, static_cast<u32>(keys.size()));
            for (const std::string& key : keys) w.put_string(key);
            return kOk;
        }
        case component::kDispenseBehavior: {  // DispenseBehavior.CODEC (RegistryFileCodec): an entry's name, or a list written
                                              // out
            std::string name;
            if (as_identifier(t, name)) {
                if (reg::find_carried(reg::registries[reg::dispense_behavior::kRegistry], name) == reg::kGone) return kBad;
                w.root(nbt::kString);
                w.put_string(name);
                return kOk;
            }
            if (t.collection() && t.size() > kMostDispenseBehaviors) return kNotRead;
            std::vector<DispenseBehavior> all;
            std::string why;
            if (!read_dispense_behaviors(t, all, why, partial)) return kBad;
            w.root(nbt::kList);
            w.begin_list(all.empty() ? nbt::kEnd : nbt::kCompound, static_cast<u32>(all.size()));
            write_dispense_behaviors(all, w);
            return w.buf().len > kMostDispenseBytes ? kNotRead : kOk;
        }
        case component::kContainerLoot: {  // SeededContainerLoot: loot_table (a key), seed (a long, 0 if left out)
            std::string table;
            if (t.type != nbt::kCompound || !as_identifier(t.get("loot_table"), table)) return kBad;
            const Tag seed = t.get("seed");
            if (seed && !seed.numeric() && !partial) return kBad;
            w.root(nbt::kCompound);
            w.put_string("loot_table", table);
            if (seed.numeric() && seed.as_long() != 0) w.put_long("seed", seed.as_long());
            w.end_compound();
            return kOk;
        }
        case component::kMapDecorations: {  // a map of any names to {type, x, z, rotation}
            if (t.type != nbt::kCompound) return kBad;
            w.root(nbt::kCompound);
            const nbt::ByName marks(t);
            for (const Tag e : t.entries()) {
                if (!marks.kept(e)) continue;
                u32 kind;
                const Tag x = e.get("x"), z = e.get("z"), rotation = e.get("rotation");
                if (e.type != nbt::kCompound || !as_entry(e.get("type"), sreg::kMapDecorationTypeNames, kind) || !x.numeric() ||
                    !z.numeric() || !rotation.numeric()) {
                    if (partial) continue;
                    return kBad;
                }
                w.entry(nbt::kCompound, e.name());
                w.put_string("type", sreg::kMapDecorationTypeNames[kind]);
                w.put_double("x", x.as_double());
                w.put_double("z", z.as_double());
                w.put_float("rotation", static_cast<float>(rotation.as_double()));
                w.end_compound();
            }
            w.end_compound();
            return kOk;
        }
        case component::kDebugStickState: {  // a map of blocks to the name of one of their properties
            if (t.type != nbt::kCompound) return kBad;
            w.root(nbt::kCompound);
            const nbt::ByName blocks(t);
            for (const Tag e : t.entries()) {
                if (!blocks.kept(e)) continue;
                std::string block, property;
                proto::Identifier id;
                const std::string key = nbt::to_utf8(e.name());  // (the identifier is views into it)
                u32 b = world::kNoId;
                if (proto::parse_identifier(key, id) && as_string(e, property)) {
                    block.assign(id.ns).append(":").append(id.path);
                    b = world::find_block(block);
                }
                if (b != world::kNoId && has_property(b, property))
                    w.put_string(block, property);
                else if (!partial)
                    return kBad;
            }
            w.end_compound();
            return kOk;
        }
        case component::kLock: {  // LockCode: an ItemPredicate - items, count, components, predicates
            if (t.type != nbt::kCompound) return kBad;
            w.root(nbt::kCompound);
            // (Each of them may be left out; one of a kept lock that is none is, and the lock asks less than it did.)
            if (const Tag items = t.get("items")) {  // a HolderSet of items: "#tag", one name, or a list of names
                base::ByteBuf set;
                Out to_set{set, partial};
                const Verdict v = holders_from(items, to_set, "minecraft:item", world::find_item);
                if (v != kOk && !partial) return v;
                if (v == kOk && set.data[0] == 0 && !partial) {
                    Reader named(set.data + 1, set.len - 1);
                    if (!registry_has_tag("minecraft:item", take_str(named))) return kBad;
                }
                if (Reader in(set.data, set.len); v == kOk) holders_to(in, w, "items", world::item_name);
            }
            if (const Tag count = t.get("count")) {  // MinMaxBounds.Ints: {min, max}, or one number for both
                i32 min = 0, max = 0;
                bool has_min = false, has_max = false, right = true;
                if (count.type == nbt::kCompound) {
                    const Tag lo = count.get("min"), hi = count.get("max");
                    has_min = as_int(lo, min), has_max = as_int(hi, max);
                    right = has_min == static_cast<bool>(lo) && has_max == static_cast<bool>(hi);
                } else {
                    right = has_min = has_max = as_int(count, min);
                    max = min;
                }
                if (has_min && has_max && min > max) right = has_min = has_max = false;
                if (!right && !partial) return kBad;
                if (has_min && has_max && min == max) {
                    w.put_int("count", min);
                } else if (has_min || has_max) {
                    w.begin_compound("count");
                    if (has_min) w.put_int("min", min);
                    if (has_max) w.put_int("max", max);
                    w.end_compound();
                }
            }
            if (const Tag components = t.get("components")) {  // DataComponentExactPredicate: components and their values
                if (components.type != nbt::kCompound && !partial) return kBad;
                bool any = false;
                base::ByteBuf value;
                const auto one = [&](Tag e) {
                    const u32 of = find_component(nbt::to_utf8(e.name()));
                    if (of == kNoComponent || transient(of)) return kBad;
                    value.clear();
                    if (const Verdict v = value_from_nbt(of, e, value, partial); v != kOk) return v;
                    if (!any) w.begin_compound("components");
                    any = true;
                    Reader stored(value.data, value.len);
                    to(of, stored, w, component::kNames[of]);
                    return kOk;
                };
                if (components.type == nbt::kCompound) {
                    const nbt::ByName names(components);
                    for (const Tag e : components.entries())
                        if (names.kept(e))
                            if (const Verdict v = one(e); v != kOk && !(v == kBad && partial)) return v;
                }
                if (any) w.end_compound();
            }
            if (const Tag predicates = t.get("predicates")) {  // tests of components: not read
                if (predicates.type != nbt::kCompound && !partial) return kBad;
                if (predicates.type == nbt::kCompound && predicates.size() != 0) return kNotRead;
            }
            w.end_compound();
            return kOk;
        }
        default: return kNotRead;
    }
}

// ---------------------------------------------------------------------------- the components, each both ways
//
// `from`: the tag its Codec reads -> the bytes its StreamCodec writes (unchecked: check_value
// follows). `to`: those bytes -> the entry its Codec writes.

// Filterable.codec: {raw, filtered}, or what is raw alone.
template <class Value>
Verdict filterable_from(Tag t, Out& out, Value&& value) {
    const Tag raw = t.type == nbt::kCompound ? t.get("raw") : Tag{};
    if (!raw) {
        const Verdict v = value(t, out);
        if (v == kOk) out.u8v(0);
        return v;
    }
    const u32 at = out.b.len;
    if (const Verdict v = value(raw, out); v != kOk) return out.b.len = at, v;
    return maybe(t.get("filtered"), out, value);
}
// ...of a string of at most `max` (Codec.string(0, max)).
Verdict filterable_string_from(Tag t, Out& out, u32 max) {
    return filterable_from(t, out, [max](Tag of, Out& to) { return limited_from(of, to, max); });
}
void filterable_string_to(Reader& in, nbt::Writer& w) {  // the entries of {raw, filtered}; the compound is the caller's
    w.put_string("raw", take_str(in));
    if (in.u8v()) w.put_string("filtered", take_str(in));
}

// MobEffectInstance.CODEC / Details.MAP_CODEC, after the "id".
Verdict effect_details_from(Tag t, Out& out, u32 depth) {
    i32 amplifier, duration;
    bool ambient, particles, icon;
    // ExtraCodecs.UNSIGNED_BYTE: a byte, read as 0..255.
    if (!optional(out, t, "amplifier", amplifier, 0, [](Tag f, i32& v) {
            if (!f.numeric()) return false;
            v = static_cast<u8>(f.as_int());
            return true;
        }))
        return kBad;
    if (!optional(out, t, "duration", duration, 0, as_int) || !optional(out, t, "ambient", ambient, false, as_bool) ||
        !optional(out, t, "show_particles", particles, true, as_bool) || !optional(out, t, "show_icon", icon, particles, as_bool))
        return kBad;
    out.varint(static_cast<u32>(amplifier));
    out.varint(static_cast<u32>(duration));
    out.u8v(ambient);
    out.u8v(particles);
    out.u8v(icon);
    return maybe(t.get("hidden_effect"), out, [&](Tag hidden, Out& to) {
        if (hidden.type != nbt::kCompound) return kBad;
        return depth >= 8 ? kNotRead : effect_details_from(hidden, to, depth + 1);
    });
}
void effect_details_to(Reader& in, nbt::Writer& w) {
    const u32 amplifier = in.varint();
    const i32 duration = static_cast<i32>(in.varint());
    const bool ambient = in.u8v(), particles = in.u8v(), icon = in.u8v(), hidden = in.u8v();
    if (amplifier != 0) put_real_byte(w, "amplifier", amplifier);
    if (duration != 0) w.put_int("duration", duration);
    if (ambient) w.put_byte("ambient", 1);
    if (!particles) w.put_byte("show_particles", 0);
    w.put_byte("show_icon", icon);
    if (hidden) {
        w.begin_compound("hidden_effect");
        effect_details_to(in, w);
        w.end_compound();
    }
}
// SuspiciousStewEffects.Entry.CODEC.
Verdict stew_entry_from(Tag t, Out& out) {
    u32 id;
    if (t.type != nbt::kCompound || !as_entry(t.get("id"), sreg::kMobEffectNames, id)) return kBad;
    i32 duration = 160;  // lenientOptionalFieldOf: a duration that is no number is the default
    if (const Tag d = t.get("duration"); d && d.numeric()) duration = d.as_int();
    out.varint(id);
    out.varint(static_cast<u32>(duration));
    return kOk;
}
Verdict effect_from(Tag t, Out& out) {
    u32 id;
    if (t.type != nbt::kCompound || !as_entry(t.get("id"), sreg::kMobEffectNames, id)) return kBad;
    out.varint(id);
    return effect_details_from(t, out, 0);
}
void effect_to(Reader& in, nbt::Writer& w) {
    w.put_string("id", sreg::kMobEffectNames[in.varint()]);
    effect_details_to(in, w);
}

Verdict explosion_from(Tag t, Out& out) {
    u32 shape;
    if (t.type != nbt::kCompound || !as_enum(t.get("shape"), kFireworkShapes, shape)) return kBad;
    out.varint(shape);
    for (const std::string_view key : {"colors", "fade_colors"})
        if (const Verdict v = some_of(t.get(key), out, int_from); v != kOk) return v;
    bool trail, twinkle;
    if (!optional(out, t, "has_trail", trail, false, as_bool) || !optional(out, t, "has_twinkle", twinkle, false, as_bool))
        return kBad;
    out.u8v(trail);
    out.u8v(twinkle);
    return kOk;
}
void explosion_to(Reader& in, nbt::Writer& w) {
    w.put_string("shape", kFireworkShapes[in.varint()]);
    for (const std::string_view key : {"colors", "fade_colors"}) {
        std::vector<i32> colours(in.varint());
        for (i32& c : colours) c = static_cast<i32>(in.be32());
        if (!colours.empty()) put_ints(w, key, colours);
    }
    if (in.u8v()) w.put_byte("has_trail", 1);
    if (in.u8v()) w.put_byte("has_twinkle", 1);
}

// ConsumeEffect.CODEC: its type by name, and beside it what that one has.
Verdict consume_effects_from(Tag list, Out& out) {
    return some_of(list, out, [](Tag e, Out& to) {
        u32 type;
        if (e.type != nbt::kCompound || !as_entry(e.get("type"), kConsumeEffects, type)) return kBad;
        to.varint(type);
        switch (type) {
            case consume_effect::kApplyEffects: {
                const Tag effects = e.get("effects");
                float probability;
                if (!effects.collection() || !optional(to, e, "probability", probability, 1.0f, as_float_to<1>)) return kBad;
                if (const Verdict v = all_of(effects.elements(), to, effect_from); v != kOk) return v;
                to.be32(std::bit_cast<u32>(probability));
                return kOk;
            }
            case consume_effect::kRemoveEffects:
                return holders_from(e.get("effects"), to, "minecraft:mob_effect", find_in(sreg::kMobEffectNames));
            case consume_effect::kTeleportRandomly: {
                float diameter;
                bool trail;
                if (!optional(to, e, "diameter", diameter, 16.0f, as_positive) ||
                    !optional(to, e, "directional_particles", trail, true, as_bool))
                    return kBad;
                to.be32(std::bit_cast<u32>(diameter));
                to.u8v(trail);
                return kOk;
            }
            case consume_effect::kPlaySound: return sound_from(e.get("sound"), to);
            default: return kOk;  // clear_all_effects: nothing beside it
        }
    });
}
// ...as a list that is left out where there is nothing in it.
void consume_effects_to(Reader& in, nbt::Writer& w, std::string_view name) {
    const u32 n = in.varint();
    if (n == 0) return;
    w.begin_list(name, nbt::kCompound, n);
    for (u32 i = 0; i < n; ++i) {
        const u32 type = in.varint();
        w.put_string("type", kConsumeEffects[type]);
        switch (type) {
            case consume_effect::kApplyEffects: {
                const u32 effects = in.varint();
                w.begin_list("effects", effects ? nbt::kCompound : nbt::kEnd, effects);
                for (u32 k = 0; k < effects; ++k) {
                    effect_to(in, w);
                    w.end_compound();
                }
                if (const float probability = in.f32(); probability != 1.0f) w.put_float("probability", probability);
                break;
            }
            case consume_effect::kRemoveEffects: holders_to(in, w, "effects", named_in(sreg::kMobEffectNames)); break;
            case consume_effect::kTeleportRandomly:
                if (const float diameter = in.f32(); diameter != 16.0f) w.put_float("diameter", diameter);
                if (!in.u8v()) w.put_byte("directional_particles", 0);
                break;
            case consume_effect::kPlaySound: sound_to(in, w, "sound"); break;
            default: break;
        }
        w.end_compound();
    }
}

// An optional sound of a record (SoundEvent.CODEC.optionalFieldOf(key)), and back.
// A float that is left out where it is the one that is meant when nothing is said.
void put_unless(nbt::Writer& w, std::string_view name, float v, float otherwise) {
    if (std::bit_cast<u32>(v) != std::bit_cast<u32>(otherwise)) w.put_float(name, v);
}

constexpr std::string_view kConditions[] = {"dismount_conditions", "knockback_conditions", "damage_conditions"};

// BlocksAttacks.CODEC: what the reductions and the wear are where nothing is said of them, as their StreamCodecs write it - one,
// of ninety degrees, of any damage, that takes it all; (1, 0, 1).
constexpr u8 kTakesAll[] = {1, 0x42, 0xB4, 0, 0, 0, 0, 0, 0, 0, 0x3F, 0x80, 0, 0},
             kWearsByAll[] = {0x3F, 0x80, 0, 0, 0, 0, 0, 0, 0x3F, 0x80, 0, 0};
// Whether that is what comes next, which is then behind.
bool as_ever(Reader& in, std::span<const u8> otherwise) {
    if (in.remaining() < otherwise.size() || std::memcmp(in.p, otherwise.data(), otherwise.size()) != 0) return false;
    in.bytes(otherwise.size());
    return true;
}

// ResolvableInt.CODEC, ResolvableFloat.CODEC (`whole`: the first): a number, or a name.
bool resolvable_from(Tag t, bool whole, Out& out) {
    i32 number;
    float v;
    std::string name;
    if (whole ? as_int(t, number) : as_float(t, v)) {
        out.u8v(1);
        out.be32(whole ? static_cast<u32>(number) : std::bit_cast<u32>(v));
        return true;
    }
    if (!as_identifier(t, name)) return false;
    out.u8v(0);
    out.str(name);
    return true;
}
void resolvable_to(Reader& in, nbt::Writer& w, std::string_view key, bool whole) {
    if (!in.u8v())
        w.put_string(key, take_str(in));
    else if (whole)
        w.put_int(key, static_cast<i32>(in.be32()));
    else
        w.put_float(key, in.f32());
}

// AttackRange.CODEC, in the order of its StreamCodec: what each of the six is called, what it is where nothing is said, and what
// it is at the most.
constexpr struct {
    std::string_view name;
    float otherwise, most;
} kReaches[] = {{"min_reach", 0.0f, 64.0f},          {"max_reach", 3.0f, 64.0f},    {"min_creative_reach", 0.0f, 64.0f},
                {"max_creative_reach", 5.0f, 64.0f}, {"hitbox_margin", 0.3f, 1.0f}, {"mob_factor", 1.0f, 2.0f}};

// ExtraCodecs.RGB_COLOR_CODEC: an int, or three floats of 0..1.
Verdict colour_from(Tag t, Out& out) {
    if (!t.collection()) return int_from(t, out);
    float part[3];
    u32 n = 0;
    for (const Tag e : t.elements()) {
        float f;
        if (!as_float(e, f)) {
            if (!out.partial) return kBad;
            continue;
        }
        if (n < 3) part[n] = f;
        ++n;
    }
    if (n < 3 || (n > 3 && !out.partial)) return kBad;  // (Util.fixedSize: of too many the first)
    u32 rgb = 0xFF;                                     // ARGB.colorFromFloat(1, r, g, b)
    for (const float f : part) rgb = rgb << 8 | (static_cast<u32>(proto::floor_int(static_cast<double>(f * 255.0f))) & 0xFF);
    out.be32(rgb);
    return kOk;
}

// AdventureModePredicate.CODEC (ExtraCodecs.compactListCodec): one BlockPredicate, or a list of some.
Verdict block_predicate_from(Tag t, Out& out) {
    if (t.type != nbt::kCompound) return kBad;
    const Tag state = t.get("state"), components = t.get("components"), tests = t.get("predicates");
    if (const Verdict v = maybe(t.get("blocks"), out,
                                [](Tag of, Out& to) { return holders_from(of, to, "minecraft:block", world::find_block); });
        v != kOk)
        return v;
    const Verdict properties = maybe(state, out, [](Tag all, Out& to) {
        if (all.type != nbt::kCompound) return kBad;
        return all_of(all.entries(), to, [](Tag e, Out& one) {  // Codec.unboundedMap
            one.str(nbt::to_utf8(e.name()));
            std::string value;
            const bool exact = as_string(e, value);
            one.u8v(exact);
            if (exact) {
                one.str(value);
                return kOk;
            }
            if (e.type != nbt::kCompound) return kBad;
            for (const char* const end : {"min", "max"}) {
                if (const Verdict v = maybe(e.get(end), one, string_from); v != kOk) return v;
            }
            return kOk;
        });
    });
    if (properties != kOk) return properties;
    if (const Verdict v = maybe(t.get("nbt"), out, [](Tag tag, Out& to) { return from(component::kCustomData, tag, to); });
        v != kOk)
        return v;  // TagParser.LENIENT_CODEC
    for (const Tag map : {components, tests})
        if (map && map.type != nbt::kCompound && !out.partial) return kBad;
    if (components.type == nbt::kCompound && components.size() != 0 && patch_depth == kMaxPatchDepth) return kNotRead;
    if (tests.type == nbt::kCompound && tests.size() != 0) return kNotRead;
    const InPatch deeper;
    if (components.type != nbt::kCompound) {
        out.varint(0);
    } else if (const Verdict v = all_of(components.entries(), out,
                                        [](Tag e, Out& to) {
                                            const u32 type = find_component(nbt::to_utf8(e.name()));
                                            if (type == kNoComponent || transient(type)) return kBad;
                                            to.varint(type);
                                            return value_from_nbt(type, e, to.b, to.partial);
                                        });
               v != kOk) {
        return v;
    }
    out.varint(0);  // (tests)
    return kOk;
}
// ...the entries of one, into the compound that is open.
void block_predicate_to(Reader& in, nbt::Writer& w) {
    if (in.u8v()) holders_to(in, w, "blocks", world::block_name);
    if (in.u8v()) {
        w.begin_compound("state");
        for (u32 n = in.varint(); n > 0; --n) {
            const std::string name(take_str(in));
            if (in.u8v()) {
                w.put_string(name, take_str(in));
                continue;
            }
            w.begin_compound(name);
            for (const char* const end : {"min", "max"})
                if (in.u8v()) w.put_string(end, take_str(in));
            w.end_compound();
        }
        w.end_compound();
    }
    if (in.u8v()) {
        const Stored t = take_tag(in);
        w.put_raw("nbt", passed_on(t.type), t.payload);
    }
    if (const u32 n = in.varint()) {
        w.begin_compound("components");
        for (u32 i = 0; i < n && in.ok; ++i) {
            const u32 type = in.varint();
            if (type >= component::kCount) return;  // (never so: t_block_predicates)
            to(type, in, w, component::kNames[type]);
        }
        w.end_compound();
    }
    in.varint();  // (no tests: t_block_predicates)
}

Verdict from(u32 type, Tag t, Out& out) {
    if (const u32 registry = registry_of(type); registry != kNoRegistry || type == component::kVillagerVariant) {
        u32 id;
        if (registry != kNoRegistry ? !as_entry(t, registry, out, id) : !as_entry(t, sreg::kVillagerTypeNames, id)) return kBad;
        out.varint(id);
        return kOk;
    }
    if (const std::span<const variant::Named> values = enum_values(type); !values.empty()) {
        std::string name;
        if (!as_string(t, name)) return kBad;
        for (const variant::Named& v : values) {
            if (v.name != name) continue;
            out.varint(v.id);
            return kOk;
        }
        return kBad;
    }
    switch (type) {
        case component::kCustomName:
        case component::kItemName: return text_from(t, out);
        case component::kLore: {  // ItemLore.CODEC: at most 256 lines
            return t.collection() ? all_of(t.elements(), out, text_from, 0, {0, 256}) : kBad;
        }
        case component::kAttributeModifiers: {  // ItemAttributeModifiers.CODEC: a list of {type, id, amount, operation, slot,
                                                // display}
            if (!t.collection()) return kBad;
            return all_of(t.elements(), out, [](Tag e, Out& to) {
                if (e.type != nbt::kCompound) return kBad;
                std::string attribute, id;
                u32 operation, slot;
                if (!as_identifier(e.get("type"), attribute) || !as_identifier(e.get("id"), id) || !e.get("amount").numeric() ||
                    !as_enum(e.get("operation"), kOperations, operation) ||
                    !optional(to, e, "slot", slot, 0u, [](Tag f, u32& v) { return as_enum(f, kSlotGroupNames, v); }))
                    return kBad;
                const auto* const all = proto::gen::attribute::kInfo;
                const auto* const its =
                    std::find_if(all, all + proto::gen::attribute::kCount, [&](const auto& a) { return a.name == attribute; });
                if (its == all + proto::gen::attribute::kCount) return kBad;
                to.varint(static_cast<u32>(its - all));
                to.str(id);
                u8 amount[8];
                proto::put_f64(amount, e.get("amount").as_double());
                to.bytes(amount);
                to.varint(operation);
                to.varint(slot);
                const Tag display = e.get("display");  // (as it is, where nothing is said)
                u32 shown = 0;
                base::ByteBuf words;
                const Verdict v = [&] {
                    Out text{words, to.partial};
                    if (!display) return kOk;
                    if (display.type != nbt::kCompound || !as_enum(display.get("type"), kDisplays, shown)) return kBad;
                    if (shown != 2) return kOk;
                    return display.get("value") ? text_from(display.get("value"), text) : kBad;
                }();
                if (v == kBad && to.partial)
                    shown = 0;
                else if (v != kOk)
                    return v;
                to.varint(shown);
                if (shown == 2) to.bytes({words.data, words.len});
                return kOk;
            });
        }
        case component::kCustomData:
        case component::kBucketEntityData: {  // CustomData.COMPOUND_TAG_CODEC: a compound, or its SNBT in a string
            if (t.type == nbt::kString) {
                base::ByteBuf read;
                nbt::SnbtError why;
                if (!nbt::read_snbt_fully(nbt::to_utf8(t.str()), read, why) || read.data[0] != nbt::kCompound) return kBad;
                out.bytes({read.data, read.len});
                return kOk;
            }
            if (t.type != nbt::kCompound) return kBad;
            out.u8v(nbt::kCompound);
            out.bytes(t.bytes());
            return kOk;
        }
        case component::kEntityData:
        case component::kBlockEntityData: return typed_data_from(t, out, type == component::kEntityData);
        case component::kWritableBookContent: {
            if (t.type != nbt::kCompound) return kBad;
            return some_of(t.get("pages"), out, [](Tag page, Out& to) { return filterable_string_from(page, to, 1024); },
                           {0, 100});
        }
        case component::kWrittenBookContent: {
            if (t.type != nbt::kCompound) return kBad;
            if (const Verdict v = filterable_string_from(t.get("title"), out, 32); v != kOk) return v;
            std::string author;
            i32 generation;
            bool resolved;
            if (!as_string(t.get("author"), author) || !optional(out, t, "generation", generation, 0, as_int_of<0, 3>) ||
                !optional(out, t, "resolved", resolved, false, as_bool))
                return kBad;
            out.str(author);
            out.varint(static_cast<u32>(generation));
            const auto page = [](Tag of, Out& to) { return filterable_from(of, to, text_from); };
            if (const Verdict v = some_of(t.get("pages"), out, page); v != kOk) return v;
            out.u8v(resolved);
            return kOk;
        }
        case component::kSignTextFront:
        case component::kSignTextBack: {  // SignText.CODEC
            if (t.type != nbt::kCompound) return kBad;
            const auto lines = [](Tag list, Out& to) {  // ComponentSerialization.CODEC.listOf(4, 4)
                if (!list.collection()) return kBad;
                base::ByteBuf four;
                Out into{four, to.partial};
                const Verdict v = all_of(list.elements(), into, text_from, 0, {4, 4});
                if (v == kOk) to.bytes({four.data + 1, four.len - 1});  // (behind how many there are, which nobody is told)
                return v;
            };
            if (const Verdict v = lines(t.get("messages"), out); v != kOk) return v;
            // lenientOptionalFieldOf: filtered lines of which one is none, or that are not four, are none.
            base::ByteBuf filtered;
            Out to_filtered{filtered};
            const bool has = lines(t.get("filtered_messages"), to_filtered) == kOk;
            out.u8v(has);
            if (has) out.bytes({filtered.data, filtered.len});
            u32 colour;
            bool glowing;
            if (!optional(out, t, "color", colour, 15u, [](Tag f, u32& v) { return as_enum(f, kDyes, v); }) ||
                !optional(out, t, "has_glowing_text", glowing, false, as_bool))
                return kBad;
            out.varint(colour);
            out.u8v(glowing);
            return kOk;
        }
        case component::kMaxStackSize:
        case component::kMaxDamage:
        case component::kDamage:
        case component::kRepairCost:
        case component::kOminousBottleAmplifier:
        case component::kMapId: {
            i32 v;
            if (!as_int(t, v)) return kBad;
            out.varint(static_cast<u32>(v));
            return kOk;
        }
        case component::kEnchantable: {  // Enchantable.CODEC: {value: ExtraCodecs.POSITIVE_INT}
            i32 v;
            if (t.type != nbt::kCompound || !as_int(t.get("value"), v) || v <= 0) return kBad;
            out.varint(static_cast<u32>(v));
            return kOk;
        }
        case component::kVillagerFood: {  // VillagerFood.CODEC: {nutrition: ExtraCodecs.POSITIVE_INT}
            i32 v;
            if (t.type != nbt::kCompound || !as_int(t.get("nutrition"), v) || v <= 0) return kBad;
            out.varint(static_cast<u32>(v));
            return kOk;
        }
        case component::kFood: {  // FoodProperties.DIRECT_CODEC
            i32 nutrition;
            float saturation;
            bool always;
            if (t.type != nbt::kCompound || !as_int(t.get("nutrition"), nutrition) ||
                !as_float(t.get("saturation"), saturation) || !optional(out, t, "can_always_eat", always, false, as_bool))
                return kBad;
            out.varint(static_cast<u32>(nutrition));
            out.be32(std::bit_cast<u32>(saturation));
            out.u8v(always);
            return kOk;
        }
        case component::kConsumable: {
            float seconds;
            u32 animation;
            bool crumbs;
            if (t.type != nbt::kCompound || !optional(out, t, "consume_seconds", seconds, kConsumeSeconds, as_amount) ||
                !optional(out, t, "animation", animation, kAnimationEat,
                          [](Tag f, u32& v) { return as_enum(f, kItemUseAnimations, v); }) ||
                !optional(out, t, "has_consume_particles", crumbs, true, as_bool))
                return kBad;
            out.be32(std::bit_cast<u32>(seconds));
            out.varint(animation);
            if (const Verdict v = optional_sound_from(t, "sound", out); v != kOk) return v;
            out.u8v(crumbs);
            return consume_effects_from(t.get("on_consume_effects"), out);
        }
        case component::kUseRemainder: return template_from(t, out);  // UseRemainder.CODEC: a template and nothing around it
        case component::kEquippable: {
            u32 slot;
            if (t.type != nbt::kCompound || !as_enum(t.get("slot"), equip::kNames, slot)) return kBad;
            out.varint(equip::kIds[slot]);
            if (const Verdict v = optional_sound_from(t, "equip_sound", out); v != kOk) return v;
            for (const std::string_view key : {"asset_id", "camera_overlay"})
                if (const Verdict v = maybe(t.get(key), out, identifier_from); v != kOk) return v;
            if (const Verdict v = maybe(t.get("allowed_entities"), out,
                                        [](Tag allowed, Out& to) {
                                            return holders_from(allowed, to, "minecraft:entity_type", world::find_entity_type);
                                        });
                v != kOk)
                return v;
            for (const auto& [key, otherwise] : kEquippableBits) {
                bool is;
                if (!optional(out, t, key, is, otherwise, as_bool)) return kBad;
                out.u8v(is);
            }
            return optional_sound_from(t, "shearing_sound", out);
        }
        case component::kAttackRange: {
            if (t.type != nbt::kCompound) return kBad;
            for (const auto& reach : kReaches) {
                float v;
                const auto within = [&](Tag f, float& to) { return as_float(f, to) && to >= 0.0f && to <= reach.most; };
                if (!optional(out, t, reach.name, v, reach.otherwise, within)) return kBad;
                out.be32(std::bit_cast<u32>(v));
            }
            return kOk;
        }
        case component::kPiercingWeapon: {
            bool knocks, dismounts;
            if (t.type != nbt::kCompound || !optional(out, t, "deals_knockback", knocks, true, as_bool) ||
                !optional(out, t, "dismounts", dismounts, false, as_bool))
                return kBad;
            out.u8v(knocks);
            out.u8v(dismounts);
            if (const Verdict v = optional_sound_from(t, "sound", out); v != kOk) return v;
            return optional_sound_from(t, "hit_sound", out);
        }
        case component::kKineticWeapon: {
            i32 again, delay;
            if (t.type != nbt::kCompound || !optional(out, t, "contact_cooldown_ticks", again, 10, as_int_of<0>) ||
                !optional(out, t, "delay_ticks", delay, 0, as_int_of<0>))
                return kBad;
            out.varint(static_cast<u32>(again));
            out.varint(static_cast<u32>(delay));
            for (const std::string_view name : kConditions) {
                const Verdict v = maybe(t.get(name), out, [](Tag c, Out& to) {
                    i32 ticks;
                    float speed, relative;
                    if (c.type != nbt::kCompound || !as_int_of<0>(c.get("max_duration_ticks"), ticks) ||
                        !optional(to, c, "min_speed", speed, 0.0f, as_float) ||
                        !optional(to, c, "min_relative_speed", relative, 0.0f, as_float))
                        return kBad;
                    to.varint(static_cast<u32>(ticks));
                    to.be32(std::bit_cast<u32>(speed));
                    to.be32(std::bit_cast<u32>(relative));
                    return kOk;
                });
                if (v != kOk) return v;
            }
            float forward, worth;
            if (!optional(out, t, "forward_movement", forward, 0.0f, as_float) ||
                !optional(out, t, "damage_multiplier", worth, 1.0f, as_float))
                return kBad;
            out.be32(std::bit_cast<u32>(forward));
            out.be32(std::bit_cast<u32>(worth));
            if (const Verdict v = optional_sound_from(t, "sound", out); v != kOk) return v;
            return optional_sound_from(t, "hit_sound", out);
        }
        case component::kBlocksAttacks: {
            const auto damages = [](Tag set, Out& into) {
                return maybe(set, into, [](Tag of, Out& to) { return holders_from(of, to, reg::damage_type::kRegistry); });
            };
            float delay, scale;
            if (t.type != nbt::kCompound || !optional(out, t, "block_delay_seconds", delay, 0.0f, as_amount) ||
                !optional(out, t, "disable_cooldown_scale", scale, 1.0f, as_amount))
                return kBad;
            out.be32(std::bit_cast<u32>(delay));
            out.be32(std::bit_cast<u32>(scale));
            if (const Tag all = t.get("damage_reductions"); !all.collection()) {
                if (all && !out.partial) return kBad;
                out.bytes(kTakesAll);
            } else {
                const Verdict v = all_of(all.elements(), out, [&](Tag one, Out& to) {
                    float angle, base, factor;
                    if (one.type != nbt::kCompound ||
                        !optional(to, one, "horizontal_blocking_angle", angle, 90.0f, as_positive) ||
                        !as_float(one.get("base"), base) || !as_float(one.get("factor"), factor))
                        return kBad;
                    to.be32(std::bit_cast<u32>(angle));
                    if (const Verdict of = damages(one.get("type"), to); of != kOk) return of;
                    to.be32(std::bit_cast<u32>(base));
                    to.be32(std::bit_cast<u32>(factor));
                    return kOk;
                });
                if (v != kOk) return v;
            }
            const Tag wear = t.get("item_damage");  // ItemDamageFunction.CODEC: all three, or as where nothing is said
            float threshold, base, factor;
            if (wear.type == nbt::kCompound && as_amount(wear.get("threshold"), threshold) && as_float(wear.get("base"), base) &&
                as_float(wear.get("factor"), factor)) {
                for (const float v : {threshold, base, factor}) out.be32(std::bit_cast<u32>(v));
            } else {
                if (wear && !out.partial) return kBad;
                out.bytes(kWearsByAll);
            }
            if (const Verdict v = damages(t.get("bypassed_by"), out); v != kOk) return v;
            if (const Verdict v = optional_sound_from(t, "block_sound", out); v != kOk) return v;
            return optional_sound_from(t, "disabled_sound", out);
        }
        case component::kDeathProtection:
            return t.type == nbt::kCompound ? consume_effects_from(t.get("death_effects"), out) : kBad;
        case component::kRepairable:  // {items: a HolderSet}
            return t.type == nbt::kCompound ? holders_from(t.get("items"), out, "minecraft:item", world::find_item) : kBad;
        case component::kMobVisibility: {
            float seen;
            if (t.type != nbt::kCompound || !as_float(t.get("visibility"), seen)) return kBad;
            if (const Verdict v =
                    holders_from(t.get("targeting_entity_types"), out, "minecraft:entity_type", world::find_entity_type);
                v != kOk)
                return v;
            out.be32(std::bit_cast<u32>(seen));
            return kOk;
        }
        case component::kUseEffects: {  // (UseEffects.DEFAULT)
            bool sprint, heard;
            float speed;
            if (t.type != nbt::kCompound || !optional(out, t, "can_sprint", sprint, false, as_bool) ||
                !optional(out, t, "interact_vibrations", heard, true, as_bool) ||
                !optional(out, t, "speed_multiplier", speed, 0.2f, as_float_to<1>))
                return kBad;
            out.u8v(sprint);
            out.u8v(heard);
            out.be32(std::bit_cast<u32>(speed));
            return kOk;
        }
        case component::kAttackAnimation:
        case component::kInteractAnimation: {  // (SwingAnimation.DEFAULT)
            u32 how;
            i32 ticks;
            if (t.type != nbt::kCompound ||
                !optional(out, t, "type", how, u32{proto::gen::swing_animation::kDefaultType},
                          [](Tag f, u32& v) { return as_enum(f, kSwings, v); }) ||
                !optional(out, t, "duration", ticks, i32{proto::gen::swing_animation::kDefaultTicks}, as_int_of<0>))
                return kBad;
            out.varint(how);
            out.varint(static_cast<u32>(ticks));
            return kOk;
        }
        case component::kCompostable: return t.type == nbt::kCompound && resolvable_from(t.get("layers"), true, out) ? kOk : kBad;
        case component::kCookingFuel:
            return t.type == nbt::kCompound && resolvable_from(t.get("burn_time"), true, out) &&
                           resolvable_from(t.get("speed_multiplier"), false, out)
                       ? kOk
                       : kBad;
        case component::kBrewingFuel:
            return t.type == nbt::kCompound && resolvable_from(t.get("uses"), true, out) &&
                           resolvable_from(t.get("speed_multiplier"), false, out)
                       ? kOk
                       : kBad;
        case component::kCanBreak:
        case component::kCanPlaceOn: {
            if (t.type == nbt::kCompound) {
                out.varint(1);
                return block_predicate_from(t, out);
            }
            return t.collection() ? all_of(t.elements(), out, block_predicate_from, 0, {.least = 1}) : kBad;
        }
        case component::kWeapon: {
            i32 wear;
            float seconds;
            if (t.type != nbt::kCompound || !optional(out, t, "item_damage_per_attack", wear, 1, as_int_of<0>) ||
                !optional(out, t, "disable_blocking_for_seconds", seconds, 0.0f, as_amount))
                return kBad;
            out.varint(static_cast<u32>(wear));
            out.be32(std::bit_cast<u32>(seconds));
            return kOk;
        }
        case component::kUseCooldown: {
            float seconds;
            if (t.type != nbt::kCompound || !as_positive(t.get("seconds"), seconds)) return kBad;
            out.be32(std::bit_cast<u32>(seconds));
            return maybe(t.get("cooldown_group"), out, identifier_from);
        }
        case component::kDamageResistant:  // {types: a HolderSet}
            return t.type == nbt::kCompound ? holders_from(t.get("types"), out, reg::damage_type::kRegistry) : kBad;
        case component::kTool: {
            const Tag rules = t.get("rules");
            if (t.type != nbt::kCompound || !rules || !rules.collection()) return kBad;
            const Verdict read = all_of(rules.elements(), out, [](Tag rule, Out& to) {
                if (rule.type != nbt::kCompound) return kBad;
                if (const Verdict v = holders_from(rule.get("blocks"), to, "minecraft:block", world::find_block); v != kOk)
                    return v;
                const Verdict speed = maybe(rule.get("speed"), to, [](Tag f, Out& of) {
                    float v;
                    return as_positive(f, v) ? float_from(f, of) : kBad;
                });
                return speed == kOk ? maybe(rule.get("correct_for_drops"), to, bool_from) : speed;
            });
            if (read != kOk) return read;
            float speed;
            i32 damage;
            bool creative;
            if (!optional(out, t, "default_mining_speed", speed, 1.0f, as_float) ||
                !optional(out, t, "damage_per_block", damage, 1, as_int_of<0>) ||
                !optional(out, t, "can_destroy_blocks_in_creative", creative, true, as_bool))
                return kBad;
            out.be32(std::bit_cast<u32>(speed));
            out.varint(static_cast<u32>(damage));
            out.u8v(creative);
            return kOk;
        }
        case component::kUnbreakable:
        case component::kGlider:
        case component::kWaxed: return t.type == nbt::kCompound ? kOk : kBad;  // Unit.CODEC: a map, of whatever
        case component::kEnchantmentGlintOverride: return bool_from(t, out);
        case component::kMinimumAttackCharge:
        case component::kPotionDurationScale: return float_from(t, out);
        case component::kDyedColor: return colour_from(t, out);
        case component::kRarity: {
            u32 v;
            if (!as_enum(t, kRarities, v)) return kBad;
            out.varint(v);
            return kOk;
        }
        case component::kDye:
        case component::kBaseColor:
        case component::kWolfCollar:
        case component::kCatCollar:
        case component::kSheepColor:
        case component::kShulkerColor:
        case component::kTropicalFishBaseColor:
        case component::kTropicalFishPatternColor:
        case component::kCushionColor: {
            u32 v;
            if (!as_enum(t, kDyes, v)) return kBad;
            out.varint(v);
            return kOk;
        }
        case component::kItemModel:
        case component::kTooltipStyle:
        case component::kNoteBlockSound: return identifier_from(t, out);
        case component::kEnchantments:
        case component::kStoredEnchantments: {  // a map of enchantment -> level
            if (t.type != nbt::kCompound) return kBad;
            return all_of(t.entries(), out, [](Tag e, Out& to) {
                proto::Identifier id;
                const std::string key = nbt::to_utf8(e.name());
                i32 level;
                u32 enchantment;
                if (!proto::parse_identifier(key, id) || !as_int(e, level) || level < 1 || level > 255) return kBad;
                const std::string full = std::string(id.ns).append(":").append(id.path);
                if (!as_entry(full, reg::enchantment::kRegistry, to, enchantment)) return kBad;
                to.varint(enchantment);
                to.varint(static_cast<u32>(level));
                return kOk;
            });
        }
        case component::kTooltipDisplay: {
            if (t.type != nbt::kCompound) return kBad;
            bool split, hide;
            if (!optional(out, t, "split_lines", split, true, as_bool) || !optional(out, t, "hide_tooltip", hide, false, as_bool))
                return kBad;
            out.u8v(split);
            out.u8v(hide);
            return some_of(t.get("hidden_components"), out, [](Tag e, Out& to) {
                u32 id;
                if (!as_entry(e, component::kNames, id)) return kBad;
                to.varint(id);
                return kOk;
            });
        }
        case component::kPotionContents: {  // the potion alone, or {potion, custom_color, custom_effects, custom_name}
            const auto potion = [](Tag name, Out& to) {
                u32 id;
                if (!as_entry(name, sreg::kPotionNames, id)) return kBad;
                to.varint(id);
                return kOk;
            };
            if (t.type == nbt::kString) {
                out.u8v(1);
                if (const Verdict v = potion(t, out); v != kOk) return v;
                out.u8v(0);
                out.varint(0);
                out.u8v(0);
                return kOk;
            }
            if (t.type != nbt::kCompound) return kBad;
            if (const Verdict v = maybe(t.get("potion"), out, potion); v != kOk) return v;
            if (const Verdict v = maybe(t.get("custom_color"), out, int_from); v != kOk) return v;
            if (const Verdict v = some_of(t.get("custom_effects"), out, effect_from); v != kOk) return v;
            return maybe(t.get("custom_name"), out, string_from);
        }
        case component::kSuspiciousStewEffects: return t.collection() ? all_of(t.elements(), out, stew_entry_from) : kBad;
        case component::kFireworkExplosion: return explosion_from(t, out);
        case component::kFireworks: {
            if (t.type != nbt::kCompound) return kBad;
            const Tag flight = t.get("flight_duration");
            if (flight && !flight.numeric() && !out.partial) return kBad;
            out.varint(flight.numeric() ? static_cast<u8>(flight.as_int()) : 0);  // ExtraCodecs.UNSIGNED_BYTE
            return some_of(t.get("explosions"), out, explosion_from, {0, 256});
        }
        case component::kInstrument:
        case component::kJukeboxPlayable:
        case component::kPaintingVariant: {  // a Holder: the entry's name - or the entry itself, which is not read
            if (t.type == nbt::kCompound) return kNotRead;
            u32 id;
            const u32 registry = type == component::kInstrument        ? reg::instrument::kRegistry
                                 : type == component::kJukeboxPlayable ? reg::jukebox_song::kRegistry
                                                                       : reg::painting_variant::kRegistry;
            if (!as_entry(t, registry, out, id)) return kBad;
            out.varint(id + 1);
            return kOk;
        }
        case component::kBannerPatterns: {
            if (!t.collection()) return kBad;
            return all_of(t.elements(), out, [](Tag layer, Out& to) {
                if (layer.type != nbt::kCompound) return kBad;
                const Tag pattern = layer.get("pattern");
                if (pattern.type == nbt::kCompound) return kNotRead;
                u32 id, colour;
                if (!as_entry(pattern, reg::banner_pattern::kRegistry, to, id) || !as_enum(layer.get("color"), kDyes, colour))
                    return kBad;
                to.varint(id + 1);
                to.varint(colour);
                return kOk;
            });
        }
        case component::kBlockState: {  // a map of property -> value, both strings
            if (t.type != nbt::kCompound) return kBad;
            return all_of(t.entries(), out, [](Tag e, Out& to) {
                to.str(nbt::to_utf8(e.name()));
                return string_from(e, to);
            });
        }
        // ---- stacks in stacks
        case component::kContainer: {  // a list of {slot, item}, at most 256, slots 0..255
            if (!t.collection() || (t.size() > 256 && !out.partial)) return kBad;
            std::pair<u32, u32> at[256] = {};  // where a slot's template is, and how long
            base::ByteBuf templates;
            Out to_templates{templates, out.partial};
            u32 slots = 0, read = 0;
            for (const Tag e : t.elements()) {
                i32 slot = 0;
                const bool one =
                    e.type == nbt::kCompound && as_int(e.get("slot"), slot) && slot >= 0 && slot <= 255 && e.get("item");
                const u32 start = templates.len;
                const Verdict v = one ? template_from(e.get("item"), to_templates) : kBad;
                if (v == kBad && out.partial) continue;
                if (v != kOk) return v;
                if (++read > 256) break;  // (ListCodec: of a list that is too long the first that there may be)
                at[slot] = {start, templates.len - start};
                slots = std::max(slots, static_cast<u32>(slot) + 1);
            }
            out.varint(slots);
            for (u32 i = 0; i < slots; ++i) {
                out.u8v(at[i].second != 0);
                out.bytes({templates.data + at[i].first, at[i].second});
            }
            return kOk;
        }
        case component::kBundleContents:
        case component::kChargedProjectiles: {  // a list of templates (charged: at most 1024)
            if (!t.collection()) return kBad;
            return all_of(t.elements(), out, template_from, 0, {0, type == component::kChargedProjectiles ? 1024 : ~0u});
        }
        case component::kSulfurCubeContent: return template_from(t, out);
        case component::kPotDecorations: {  // back, left, right, front: each a template, or left out
            if (t.type != nbt::kCompound) return kBad;
            for (const std::string_view side : {"back", "left", "right", "front"}) {
                if (const Verdict v = maybe(t.get(side), out, template_from); v != kOk) return v;
            }
            return kOk;
        }
        case component::kBees: {  // a list of {entity_data, ticks_in_hive, min_ticks_in_hive}
            if (!t.collection()) return kBad;
            return all_of(t.elements(), out, [](Tag e, Out& to) {
                i32 ticks, least;
                if (e.type != nbt::kCompound || !as_int(e.get("ticks_in_hive"), ticks) ||
                    !as_int(e.get("min_ticks_in_hive"), least))
                    return kBad;
                if (const Verdict v = typed_data_from(e.get("entity_data"), to, true); v != kOk) return v;
                to.varint(static_cast<u32>(ticks));
                to.varint(static_cast<u32>(least));
                return kOk;
            });
        }
        // ---- the rest of what is only data
        case component::kCustomModelData: {  // floats, flags, strings, colors: lists, each empty if left out
            if (t.type != nbt::kCompound) return kBad;
            if (const Verdict v = some_of(t.get("floats"), out, float_from); v != kOk) return v;
            if (const Verdict v = some_of(t.get("flags"), out, bool_from); v != kOk) return v;
            if (const Verdict v = some_of(t.get("strings"), out, string_from); v != kOk) return v;
            return some_of(t.get("colors"), out, colour_from);
        }
        case component::kTrim: {  // ArmorTrim: material and pattern, holders - an entry written out is not read
            if (t.type != nbt::kCompound) return kBad;
            const Tag material = t.get("material"), pattern = t.get("pattern");
            if (material.type == nbt::kCompound || pattern.type == nbt::kCompound) return kNotRead;
            u32 m, p;
            if (!as_entry(material, reg::trim_material::kRegistry, out, m) ||
                !as_entry(pattern, reg::trim_pattern::kRegistry, out, p))
                return kBad;
            out.varint(m + 1);
            out.varint(p + 1);
            return kOk;
        }
        case component::kProvidesTrimMaterial: {
            if (t.type == nbt::kCompound) return kNotRead;
            u32 id;
            if (!as_entry(t, reg::trim_material::kRegistry, out, id)) return kBad;
            out.varint(id + 1);
            return kOk;
        }
        case component::kProvidesBannerPatterns: return holders_from(t, out, reg::banner_pattern::kRegistry);
        case component::kLodestoneTracker: {  // target: {dimension, pos} or left out; tracked: true if left out
            if (t.type != nbt::kCompound) return kBad;
            bool tracked;
            if (!optional(out, t, "tracked", tracked, true, as_bool)) return kBad;
            const Verdict target = maybe(t.get("target"), out, [](Tag at, Out& to) {
                std::string dimension;
                const Tag pos = at.type == nbt::kCompound ? at.get("pos") : Tag{};  // BlockPos.CODEC: three ints
                if (!pos.collection() || !as_identifier(at.get("dimension"), dimension)) return kBad;
                if (pos.size() < 3 || (pos.size() > 3 && !to.partial)) return kBad;
                i64 c[3];
                u32 i = 0;
                for (const Tag e : pos.elements()) {
                    if (!e.numeric()) return kBad;
                    if (i < 3) c[i++] = e.as_int();  // (Util.fixedSize: of too many the first)
                }
                // On the wire a position is a long of 26 + 26 + 12 bits: one beyond it does not come back as it went.
                if (c[0] < -(1 << 25) || c[0] >= 1 << 25 || c[2] < -(1 << 25) || c[2] >= 1 << 25 || c[1] < -(1 << 11) ||
                    c[1] >= 1 << 11)
                    return kNotRead;
                to.str(dimension);
                const u64 packed = (static_cast<u64>(c[0]) & 0x3FFFFFF) << 38 | (static_cast<u64>(c[2]) & 0x3FFFFFF) << 12 |
                                   (static_cast<u64>(c[1]) & 0xFFF);
                to.be32(static_cast<u32>(packed >> 32));
                to.be32(static_cast<u32>(packed));
                return kOk;
            });
            if (target != kOk) return target;
            out.u8v(tracked);
            return kOk;
        }
        case component::kBreakSound: return sound_from(t, out);
        case component::kProfile: return profile_from(t, out);
        case component::kIntangibleProjectile:
        case component::kMapDecorations:
        case component::kDebugStickState:
        case component::kRecipes:
        case component::kLock:
        case component::kContainerLoot: return tag_component(type, t, out.b, out.partial);
        case component::kDispenseBehavior: {
            // (Of what is kept a name may be that of an entry in whose file there is a mistake today; who types it is told no.)
            u32 entry;
            if (std::string name; as_identifier(t, name) && !as_entry(name, reg::dispense_behavior::kRegistry, out, entry))
                return kBad;
            return tag_component(type, t, out.b, out.partial);
        }
        case component::kCreativeSlotLock:
        case component::kAdditionalTradeCost:
        case component::kMapPostProcessing: return kBad;  // no Codec: not a component a tag can name
        default: return kNotRead;
    }
}

void to(u32 type, Reader& in, nbt::Writer& w, std::string_view name) {
    if (const u32 registry = registry_of(type); registry != kNoRegistry || type == component::kVillagerVariant) {
        const u32 id = in.varint();
        w.put_string(name, registry != kNoRegistry ? reg::registries[registry].names[id] : sreg::kVillagerTypeNames[id]);
        return;
    }
    if (const std::span<const variant::Named> values = enum_values(type); !values.empty()) {
        const u32 id = in.varint();
        for (const variant::Named& v : values)
            if (v.id == id) w.put_string(name, v.name);
        return;
    }
    switch (type) {
        case component::kCustomName:
        case component::kItemName: {
            const Stored t = take_tag(in);
            w.put_raw(name, t.type, t.payload);
            break;
        }
        case component::kCustomData:
        case component::kBucketEntityData: {
            const Stored t = take_tag(in);
            w.put_raw(name, passed_on(t.type), t.payload);
            break;
        }
        case component::kLore: {
            std::vector<Stored> lines(in.varint());
            for (Stored& line : lines) line = take_tag(in);
            put_tags(w, name, lines);
            break;
        }
        case component::kAttributeModifiers: {
            const u32 n = in.varint();
            w.begin_list(name, n ? nbt::kCompound : nbt::kEnd, n);
            for (u32 i = 0; i < n; ++i) {
                w.put_string("type", proto::gen::attribute::kInfo[in.varint()].name);
                w.put_string("id", take_str(in));
                w.put_double("amount", in.f64());
                w.put_string("operation", kOperations[in.varint()]);
                if (const u32 slot = in.varint()) w.put_string("slot", kSlotGroupNames[slot]);
                if (const u32 shown = in.varint()) {
                    w.begin_compound("display");
                    w.put_string("type", kDisplays[shown]);
                    if (shown == 2) {
                        const Stored text = take_tag(in);
                        w.put_raw("value", text.type, text.payload);
                    }
                    w.end_compound();
                }
                w.end_compound();
            }
            break;
        }
        case component::kEntityData:
        case component::kBlockEntityData:
            w.entry(passed_on(nbt::kCompound), name);
            typed_data_to(in, w, type == component::kEntityData);
            w.end_compound();
            break;
        case component::kWritableBookContent: {
            w.begin_compound(name);
            if (const u32 pages = in.varint()) {
                w.begin_list("pages", nbt::kCompound, pages);
                for (u32 i = 0; i < pages; ++i) {
                    filterable_string_to(in, w);
                    w.end_compound();
                }
            }
            w.end_compound();
            break;
        }
        case component::kWrittenBookContent: {
            w.begin_compound(name);
            w.begin_compound("title");
            filterable_string_to(in, w);
            w.end_compound();
            w.put_string("author", take_str(in));
            if (const i32 generation = static_cast<i32>(in.varint())) w.put_int("generation", generation);
            if (const u32 pages = in.varint()) {
                w.begin_list("pages", nbt::kCompound, pages);
                for (u32 i = 0; i < pages; ++i) {
                    const Stored raw = take_tag(in);
                    w.put_raw("raw", raw.type, raw.payload);
                    if (in.u8v()) {
                        const Stored filtered = take_tag(in);
                        w.put_raw("filtered", filtered.type, filtered.payload);
                    }
                    w.end_compound();
                }
            }
            if (in.u8v()) w.put_byte("resolved", 1);
            w.end_compound();
            break;
        }
        case component::kSignTextFront:
        case component::kSignTextBack: {
            w.begin_compound(name);
            Stored lines[4];
            for (Stored& line : lines) line = take_tag(in);
            put_tags(w, "messages", lines);
            if (in.u8v()) {
                for (Stored& line : lines) line = take_tag(in);
                put_tags(w, "filtered_messages", lines);
            }
            w.put_string("color", kDyes[in.varint()]);
            w.put_byte("has_glowing_text", in.u8v());
            w.end_compound();
            break;
        }
        case component::kMaxStackSize:
        case component::kMaxDamage:
        case component::kDamage:
        case component::kRepairCost:
        case component::kOminousBottleAmplifier:
        case component::kMapId: w.put_int(name, static_cast<i32>(in.varint())); break;
        case component::kEnchantable:
            w.begin_compound(name);
            w.put_int("value", static_cast<i32>(in.varint()));
            w.end_compound();
            break;
        case component::kVillagerFood:
            w.begin_compound(name);
            w.put_int("nutrition", static_cast<i32>(in.varint()));
            w.end_compound();
            break;
        case component::kFood:
            w.begin_compound(name);
            w.put_int("nutrition", static_cast<i32>(in.varint()));
            w.put_float("saturation", in.f32());
            if (in.u8v()) w.put_byte("can_always_eat", 1);
            w.end_compound();
            break;
        case component::kConsumable:
            w.begin_compound(name);
            if (const float seconds = in.f32(); seconds != kConsumeSeconds) w.put_float("consume_seconds", seconds);
            if (const u32 animation = in.varint(); animation != kAnimationEat)
                w.put_string("animation", kItemUseAnimations[animation]);
            optional_sound_to(in, w, "sound");
            if (!in.u8v()) w.put_byte("has_consume_particles", 0);
            consume_effects_to(in, w, "on_consume_effects");
            w.end_compound();
            break;
        case component::kEquippable: {
            w.begin_compound(name);
            w.put_string("slot", equip::kNames[equip::kById[in.varint()]]);
            optional_sound_to(in, w, "equip_sound");
            for (const std::string_view key : {"asset_id", "camera_overlay"})
                if (in.u8v()) w.put_string(key, take_str(in));
            if (in.u8v()) holders_to(in, w, "allowed_entities", world::entity_type_name);
            for (const auto& [key, otherwise] : kEquippableBits)
                if (const bool is = in.u8v() != 0; is != otherwise) w.put_byte(key, is);
            optional_sound_to(in, w, "shearing_sound");
            w.end_compound();
            break;
        }
        case component::kAttackRange:
            w.begin_compound(name);
            for (const auto& reach : kReaches)
                if (const float v = in.f32(); v != reach.otherwise) w.put_float(reach.name, v);
            w.end_compound();
            break;
        case component::kPiercingWeapon:
            w.begin_compound(name);
            if (!in.u8v()) w.put_byte("deals_knockback", 0);
            if (in.u8v()) w.put_byte("dismounts", 1);
            optional_sound_to(in, w, "sound");
            optional_sound_to(in, w, "hit_sound");
            w.end_compound();
            break;
        case component::kKineticWeapon:
            w.begin_compound(name);
            if (const i32 again = static_cast<i32>(in.varint()); again != 10) w.put_int("contact_cooldown_ticks", again);
            if (const i32 delay = static_cast<i32>(in.varint()); delay != 0) w.put_int("delay_ticks", delay);
            for (const std::string_view condition : kConditions) {
                if (!in.u8v()) continue;
                w.begin_compound(condition);
                w.put_int("max_duration_ticks", static_cast<i32>(in.varint()));
                put_unless(w, "min_speed", in.f32(), 0.0f);
                put_unless(w, "min_relative_speed", in.f32(), 0.0f);
                w.end_compound();
            }
            put_unless(w, "forward_movement", in.f32(), 0.0f);
            put_unless(w, "damage_multiplier", in.f32(), 1.0f);
            optional_sound_to(in, w, "sound");
            optional_sound_to(in, w, "hit_sound");
            w.end_compound();
            break;
        case component::kBlocksAttacks: {
            const auto damages = [&](std::string_view key) {
                if (in.u8v()) holders_to(in, w, key, named_in(reg::damage_type::names()));
            };
            w.begin_compound(name);
            put_unless(w, "block_delay_seconds", in.f32(), 0.0f);
            put_unless(w, "disable_cooldown_scale", in.f32(), 1.0f);
            if (!as_ever(in, kTakesAll)) {
                const u32 n = in.varint();
                w.begin_list("damage_reductions", n ? nbt::kCompound : nbt::kEnd, n);
                for (u32 i = 0; i < n; ++i) {
                    put_unless(w, "horizontal_blocking_angle", in.f32(), 90.0f);
                    damages("type");
                    w.put_float("base", in.f32());
                    w.put_float("factor", in.f32());
                    w.end_compound();
                }
            }
            if (!as_ever(in, kWearsByAll)) {
                w.begin_compound("item_damage");
                for (const char* const of : {"threshold", "base", "factor"}) w.put_float(of, in.f32());
                w.end_compound();
            }
            damages("bypassed_by");
            optional_sound_to(in, w, "block_sound");
            optional_sound_to(in, w, "disabled_sound");
            w.end_compound();
            break;
        }
        case component::kDeathProtection:
            w.begin_compound(name);
            consume_effects_to(in, w, "death_effects");
            w.end_compound();
            break;
        case component::kRepairable:
            w.begin_compound(name);
            holders_to(in, w, "items", world::item_name);
            w.end_compound();
            break;
        case component::kMobVisibility:
            w.begin_compound(name);
            holders_to(in, w, "targeting_entity_types", world::entity_type_name);
            w.put_float("visibility", in.f32());
            w.end_compound();
            break;
        case component::kUseEffects:
            w.begin_compound(name);
            if (in.u8v()) w.put_byte("can_sprint", 1);
            if (!in.u8v()) w.put_byte("interact_vibrations", 0);
            put_unless(w, "speed_multiplier", in.f32(), 0.2f);
            w.end_compound();
            break;
        case component::kAttackAnimation:
        case component::kInteractAnimation:
            w.begin_compound(name);
            if (const u32 how = in.varint(); how != proto::gen::swing_animation::kDefaultType) w.put_string("type", kSwings[how]);
            if (const u32 ticks = in.varint(); ticks != proto::gen::swing_animation::kDefaultTicks)
                w.put_int("duration", static_cast<i32>(ticks));
            w.end_compound();
            break;
        case component::kCompostable:
            w.begin_compound(name);
            resolvable_to(in, w, "layers", true);
            w.end_compound();
            break;
        case component::kCookingFuel:
            w.begin_compound(name);
            resolvable_to(in, w, "burn_time", true);
            resolvable_to(in, w, "speed_multiplier", false);
            w.end_compound();
            break;
        case component::kBrewingFuel:
            w.begin_compound(name);
            resolvable_to(in, w, "uses", true);
            resolvable_to(in, w, "speed_multiplier", false);
            w.end_compound();
            break;
        case component::kCanBreak:
        case component::kCanPlaceOn: {
            const u32 n = in.varint();
            if (n == 1)
                w.begin_compound(name);
            else
                w.begin_list(name, nbt::kCompound, n);
            for (u32 i = 0; i < n; ++i) {
                block_predicate_to(in, w);
                w.end_compound();
            }
            break;
        }
        case component::kWeapon:
            w.begin_compound(name);
            if (const i32 wear = static_cast<i32>(in.varint()); wear != 1) w.put_int("item_damage_per_attack", wear);
            if (const float seconds = in.f32(); seconds != 0.0f) w.put_float("disable_blocking_for_seconds", seconds);
            w.end_compound();
            break;
        case component::kUseCooldown:
            w.begin_compound(name);
            w.put_float("seconds", in.f32());
            if (in.u8v()) w.put_string("cooldown_group", take_str(in));
            w.end_compound();
            break;
        case component::kDamageResistant:
            w.begin_compound(name);
            holders_to(in, w, "types", named_in(reg::damage_type::names()));
            w.end_compound();
            break;
        case component::kTool: {
            w.begin_compound(name);
            const u32 rules = in.varint();
            w.begin_list("rules", rules ? nbt::kCompound : nbt::kEnd, rules);
            for (u32 i = 0; i < rules; ++i) {
                holders_to(in, w, "blocks", world::block_name);
                if (in.u8v()) w.put_float("speed", in.f32());
                if (in.u8v()) w.put_byte("correct_for_drops", in.u8v() != 0);
                w.end_compound();
            }
            if (const float speed = in.f32(); speed != 1.0f) w.put_float("default_mining_speed", speed);
            if (const i32 damage = static_cast<i32>(in.varint()); damage != 1) w.put_int("damage_per_block", damage);
            if (!in.u8v()) w.put_byte("can_destroy_blocks_in_creative", 0);
            w.end_compound();
            break;
        }
        case component::kUnbreakable:
        case component::kGlider:
        case component::kWaxed:
            w.begin_compound(name);
            w.end_compound();
            break;
        case component::kEnchantmentGlintOverride: w.put_byte(name, in.u8v()); break;
        case component::kMinimumAttackCharge:
        case component::kPotionDurationScale: w.put_float(name, std::bit_cast<float>(in.be32())); break;
        case component::kDyedColor: w.put_int(name, static_cast<i32>(in.be32())); break;
        case component::kRarity: w.put_string(name, kRarities[in.varint()]); break;
        case component::kDye:
        case component::kBaseColor:
        case component::kWolfCollar:
        case component::kCatCollar:
        case component::kSheepColor:
        case component::kShulkerColor:
        case component::kTropicalFishBaseColor:
        case component::kTropicalFishPatternColor:
        case component::kCushionColor: w.put_string(name, kDyes[in.varint()]); break;
        case component::kItemModel:
        case component::kTooltipStyle:
        case component::kNoteBlockSound: w.put_string(name, take_str(in)); break;
        case component::kEnchantments:
        case component::kStoredEnchantments: {
            w.begin_compound(name);
            for (u32 n = in.varint(); n > 0; --n) {
                const u32 id = in.varint();
                w.put_int(reg::enchantment::names()[id], static_cast<i32>(in.varint()));
            }
            w.end_compound();
            break;
        }
        case component::kTooltipDisplay: {
            w.begin_compound(name);
            if (!in.u8v()) w.put_byte("split_lines", 0);
            if (in.u8v()) w.put_byte("hide_tooltip", 1);
            if (const u32 n = in.varint()) {
                w.begin_list("hidden_components", nbt::kString, n);
                for (u32 i = 0; i < n; ++i) w.put_string(component::kNames[in.varint()]);
            }
            w.end_compound();
            break;
        }
        case component::kPotionContents: {
            w.begin_compound(name);
            if (in.u8v()) w.put_string("potion", sreg::kPotionNames[in.varint()]);
            if (in.u8v()) w.put_int("custom_color", static_cast<i32>(in.be32()));
            if (const u32 effects = in.varint()) {
                w.begin_list("custom_effects", nbt::kCompound, effects);
                for (u32 i = 0; i < effects; ++i) {
                    effect_to(in, w);
                    w.end_compound();
                }
            }
            if (in.u8v()) w.put_string("custom_name", take_str(in));
            w.end_compound();
            break;
        }
        case component::kSuspiciousStewEffects: {
            const u32 n = in.varint();
            w.begin_list(name, n ? nbt::kCompound : nbt::kEnd, n);
            for (u32 i = 0; i < n; ++i) {
                w.put_string("id", sreg::kMobEffectNames[in.varint()]);
                if (const i32 duration = static_cast<i32>(in.varint()); duration != 160) w.put_int("duration", duration);
                w.end_compound();
            }
            break;
        }
        case component::kFireworkExplosion:
            w.begin_compound(name);
            explosion_to(in, w);
            w.end_compound();
            break;
        case component::kFireworks: {
            w.begin_compound(name);
            if (const u32 flight = in.varint()) put_real_byte(w, "flight_duration", flight);
            if (const u32 n = in.varint()) {
                w.begin_list("explosions", nbt::kCompound, n);
                for (u32 i = 0; i < n; ++i) {
                    explosion_to(in, w);
                    w.end_compound();
                }
            }
            w.end_compound();
            break;
        }
        case component::kInstrument: w.put_string(name, reg::instrument::names()[in.varint() - 1]); break;
        case component::kPaintingVariant: w.put_string(name, reg::painting_variant::names()[in.varint() - 1]); break;
        case component::kJukeboxPlayable: w.put_string(name, reg::jukebox_song::names()[in.varint() - 1]); break;
        case component::kBannerPatterns: {
            const u32 n = in.varint();
            w.begin_list(name, n ? nbt::kCompound : nbt::kEnd, n);
            for (u32 i = 0; i < n; ++i) {
                w.put_string("pattern", reg::banner_pattern::names()[in.varint() - 1]);
                w.put_string("color", kDyes[in.varint()]);
                w.end_compound();
            }
            break;
        }
        case component::kBlockState: {
            w.begin_compound(name);
            for (u32 n = in.varint(); n > 0; --n) {
                const std::string_view key = take_str(in);
                w.put_string(key, take_str(in));
            }
            w.end_compound();
            break;
        }
        // ---- stacks in stacks
        case component::kContainer: {
            ListOf slots;
            const u32 n = in.varint();
            for (u32 i = 0; i < n; ++i) {
                if (in.u8v() == 0) continue;
                slots.w.put_int("slot", static_cast<i32>(i));
                slots.w.begin_compound("item");
                template_to(in, slots.w);
                slots.w.end_compound();
                slots.w.end_compound();
                ++slots.count;
            }
            slots.put(w, name);
            break;
        }
        case component::kBundleContents:
        case component::kChargedProjectiles: {
            const u32 n = in.varint();
            w.begin_list(name, n ? nbt::kCompound : nbt::kEnd, n);
            for (u32 i = 0; i < n; ++i) {
                template_to(in, w);
                w.end_compound();
            }
            break;
        }
        case component::kUseRemainder:
        case component::kSulfurCubeContent:
            w.begin_compound(name);
            template_to(in, w);
            w.end_compound();
            break;
        case component::kPotDecorations:
            w.begin_compound(name);
            for (const std::string_view side : {"back", "left", "right", "front"}) {
                if (in.u8v() == 0) continue;
                w.begin_compound(side);
                template_to(in, w);
                w.end_compound();
            }
            w.end_compound();
            break;
        case component::kBees: {
            const u32 n = in.varint();
            w.begin_list(name, n ? nbt::kCompound : nbt::kEnd, n);
            for (u32 i = 0; i < n; ++i) {
                w.entry(passed_on(nbt::kCompound), "entity_data");
                typed_data_to(in, w, true);
                w.end_compound();
                w.put_int("ticks_in_hive", static_cast<i32>(in.varint()));
                w.put_int("min_ticks_in_hive", static_cast<i32>(in.varint()));
                w.end_compound();
            }
            break;
        }
        // ---- the rest of what is only data
        case component::kCustomModelData: {
            w.begin_compound(name);
            if (const u32 n = in.varint()) {
                w.begin_list("floats", nbt::kFloat, n);
                for (u32 i = 0; i < n; ++i) w.put_float(std::bit_cast<float>(in.be32()));
            }
            if (const u32 n = in.varint()) {
                w.begin_list("flags", nbt::kByte, n);
                for (u32 i = 0; i < n; ++i) w.put_byte(static_cast<i8>(in.u8v()));
            }
            if (const u32 n = in.varint()) {
                w.begin_list("strings", nbt::kString, n);
                for (u32 i = 0; i < n; ++i) w.put_string(take_str(in));
            }
            if (const u32 n = in.varint()) {
                w.begin_list("colors", nbt::kInt, n);
                for (u32 i = 0; i < n; ++i) w.put_int(static_cast<i32>(in.be32()));
            }
            w.end_compound();
            break;
        }
        case component::kTrim:
            w.begin_compound(name);
            w.put_string("material", reg::trim_material::names()[in.varint() - 1]);
            w.put_string("pattern", reg::trim_pattern::names()[in.varint() - 1]);
            w.end_compound();
            break;
        case component::kProvidesTrimMaterial: w.put_string(name, reg::trim_material::names()[in.varint() - 1]); break;
        case component::kProvidesBannerPatterns: holders_to(in, w, name, named_in(reg::banner_pattern::names())); break;
        case component::kLodestoneTracker: {
            w.begin_compound(name);
            if (in.u8v()) {
                w.begin_compound("target");
                w.put_string("dimension", take_str(in));
                const u64 packed = static_cast<u64>(in.be32()) << 32 | in.be32();
                const i32 pos[3] = {static_cast<i32>(static_cast<i64>(packed) >> 38),
                                    static_cast<i32>(static_cast<i64>(packed << 52) >> 52),
                                    static_cast<i32>(static_cast<i64>(packed << 26) >> 38)};
                w.put_int_array("pos", pos);
                w.end_compound();
            }
            if (!in.u8v()) w.put_byte("tracked", 0);
            w.end_compound();
            break;
        }
        case component::kBreakSound: sound_to(in, w, name); break;
        case component::kProfile:
            w.begin_compound(name);
            profile_to(in, w);
            w.end_compound();
            break;
        case component::kIntangibleProjectile:
        case component::kMapDecorations:
        case component::kDebugStickState:
        case component::kRecipes:
        case component::kLock:
        case component::kDispenseBehavior:
        case component::kContainerLoot: {
            const Stored t = take_tag(in);
            w.put_raw(name, t.type, t.payload);
            break;
        }
        default:
            // No Codec (transient): it is no part of a tag, nor of a hash - in a stack in a stack, in what a block predicate asks
            // (DataComponentExactPredicate: "filter(!type.isTransient())"). What there is of it is stepped over all the same, or
            // what is behind it in the same value would be taken for something else.
            DCHECK(transient(type));
            if (skip_value(type, in) != kOk) in.ok = false;
            break;
    }
}

}  // namespace

bool transient(u32 type) {
    return type == component::kCreativeSlotLock || type == component::kAdditionalTradeCost ||
           type == component::kMapPostProcessing;
}

Verdict tag_component(u32 type, Tag t, base::ByteBuf& out, bool partial) {
    if (!t) return kBad;
    // A lock names components, of which one may be a lock. Vanilla follows them as deep as NBT nests; each is written into the
    // one around it here, so that a lock in more than seven others is not read.
    constexpr u32 kMaxLocks = 8;
    thread_local u32 depth = 0;
    if (depth == kMaxLocks) return kNotRead;
    base::ByteBuf built;
    nbt::Writer w(built);
    ++depth;
    const Verdict v = tag_component_built(type, t, w, partial);
    --depth;
    return v == kOk ? finish_tag(built, out) : v;
}

const std::string_view kSlotGroupNames[kSlotGroups] = {"any",   "mainhand", "offhand", "hand", "feet",  "legs",
                                                       "chest", "head",     "armor",   "body", "saddle"};
u32 slots_of_group(u32 group) {
    constexpr auto bit = [](u32 slot) { return 1u << slot; };
    constexpr u32 kHands = bit(equip::kMainhand) | bit(equip::kOffhand);
    // EquipmentSlot.isArmor: HUMANOID_ARMOR and ANIMAL_ARMOR - a horse's too, and no saddle
    constexpr u32 kArmor = bit(equip::kFeet) | bit(equip::kLegs) | bit(equip::kChest) | bit(equip::kHead) | bit(equip::kBody);
    constexpr u32 kSlots[kSlotGroups] = {~0u,
                                         bit(equip::kMainhand),
                                         bit(equip::kOffhand),
                                         kHands,
                                         bit(equip::kFeet),
                                         bit(equip::kLegs),
                                         bit(equip::kChest),
                                         bit(equip::kHead),
                                         kArmor,
                                         bit(equip::kBody),
                                         bit(equip::kSaddle)};
    return group < kSlotGroups ? kSlots[group] : 0;
}

std::string_view component_name(u32 type) { return component::kNames[type]; }

u32 find_component(std::string_view name) {
    proto::Identifier id;
    if (!proto::parse_identifier(name, id)) return kNoComponent;
    for (u32 type = 0; type < component::kCount; ++type) {
        const std::string_view full = component::kNames[type];
        if (full.size() == id.size() && full.starts_with(id.ns) && full[id.ns.size()] == ':' && full.ends_with(id.path))
            return type;
    }
    return kNoComponent;
}

bool has_codec(u32 type) {
    // The components `from` reads are those components.cpp reads on the wire (every one of which
    // has a Codec in vanilla): asked of its decoder, which says kUnsupported of the others.
    static const std::vector<bool> known = [] {
        std::vector<bool> k(component::kCount);
        base::ByteBuf scratch;
        for (u32 t = 0; t < component::kCount; ++t) k[t] = !transient(t) && check_value(t, {}, scratch) != Verdict::kUnsupported;
        return k;
    }();
    return type < component::kCount && known[type];
}

Verdict value_from_nbt(u32 type, Tag value, base::ByteBuf& out, bool partial) {
    if (!value) return kBad;
    base::ByteBuf raw;
    Out to_raw{raw, partial};
    if (const Verdict v = from(type, value, to_raw); v != kOk) return v;
    return check_value(type, {raw.data, raw.len}, out, Known::kTexts);
}

bool stew_effects_from_nbt(Tag list, base::ByteBuf& out) {
    Out to{out, true};
    return list.collection() && all_of(list.elements(), to, stew_entry_from) == kOk;
}

void value_to_nbt(u32 type, std::span<const u8> value, nbt::Writer& w, std::string_view name) {
    Reader in(value);
    to(type, in, w, name);
}

// ---------------------------------------------------------------------------- HashOps
//
// HashOps.CRC32C_INSTANCE is a DynamicOps whose values are hashes: a Codec that encodes into it
// hashes what it would have written. Guava's hasher takes numbers little-endian, a string as its
// UTF-16 units, and a hash that goes into another as its four bytes, lowest first.

namespace {

struct Crc {
    u32 c = ~0u;  // CRC-32C is what the processor's instruction computes
    Crc& u8v(u8 v) {
        c = _mm_crc32_u8(c, v);
        return *this;
    }
    Crc& le16(u16 v) {
        c = _mm_crc32_u16(c, v);
        return *this;
    }
    Crc& le32(u32 v) {
        c = _mm_crc32_u32(c, v);
        return *this;
    }
    Crc& le64(u64 v) {
        c = static_cast<u32>(_mm_crc32_u64(c, v));
        return *this;
    }
    u32 done() const { return ~c; }
};

// HashOps.createString: the length in UTF-16 units, then the units. Modified UTF-8 is those
// units one by one, in one to three bytes each.
u32 hash_string(std::string_view mutf8) {
    Crc h;
    h.u8v(12).le32(nbt::utf16_length(mutf8));
    for (usize i = 0; i < mutf8.size();) {
        const u8 b = static_cast<u8>(mutf8[i]);
        const auto next = [&](usize k) { return i + k < mutf8.size() ? static_cast<u8>(mutf8[i + k]) & 0x3fu : 0u; };
        if (b < 0x80) {
            h.le16(b);
            i += 1;
        } else if ((b & 0xe0) == 0xc0) {
            h.le16(static_cast<u16>((b & 0x1fu) << 6 | next(1)));
            i += 2;
        } else {
            h.le16(static_cast<u16>((b & 0x0fu) << 12 | next(1) << 6 | next(2)));
            i += 3;
        }
    }
    return h.done();
}

u32 hash_payload(u8 type, const u8*& p, bool passed);

// A compound from its first entry on - or from its second, whose hash and whose name's are `first`. HashOps.hashMap: the
// entries in the order of their hashes, key first, as unsigned numbers (HashCode.padToLong) - whatever order they were written
// in.
u32 hash_compound(const u8*& p, bool passed, const std::pair<u32, u32>* first = nullptr) {
    std::vector<std::pair<u32, u32>> entries;
    if (first) entries.push_back(*first);
    while (const u8 type = *p++) {
        const u16 len = load_be16(p);
        const std::string_view name{reinterpret_cast<const char*>(p + 2), len};
        p += 2 + len;
        // What a click hands on is a tag passed on as it is, in a text that is none: ClickEvent.Custom's `payload`
        // (ExtraCodecs.NBT) and, of a dialog that a click opens, CustomAll's `additions` (CompoundTag.CODEC) - their bytes are
        // bytes. (By their names: a text is kept as its tag. No Codec has a boolean, or a map with one in it, under either.)
        const bool handed_on = name == "payload" || name == "additions";
        entries.emplace_back(hash_string(name), hash_payload(type, p, passed || handed_on));
    }
    std::sort(entries.begin(), entries.end());
    Crc h;
    h.u8v(2);
    for (const auto& [key, value] : entries) h.le32(key).le32(value);
    return h.u8v(3).done();
}

// What HashOps makes of one tag, as the Codec that wrote it would have had it made (`passed`:
// as NbtOps.convertTo has it made, type for type). `p` is left behind the payload.
u32 hash_payload(u8 type, const u8*& p, bool passed) {
    if (type & kPassedOn) {
        passed = true;
        type &= static_cast<u8>(~kPassedOn);
    }
    Crc h;
    switch (type) {
        case nbt::kByte:
            if (!passed) return h.u8v(13).u8v(*p++ != 0).done();  // createBoolean
            [[fallthrough]];
        case kRealByte: return h.u8v(6).u8v(*p++).done();
        case nbt::kShort: p += 2; return h.u8v(7).le16(load_be16(p - 2)).done();
        case nbt::kInt:
        case nbt::kFloat: p += 4; return h.u8v(type == nbt::kInt ? 8 : 10).le32(load_be32(p - 4)).done();
        case nbt::kLong:
        case nbt::kDouble: p += 8; return h.u8v(type == nbt::kLong ? 9 : 11).le64(load_be64(p - 8)).done();
        case nbt::kString: {
            const u16 len = load_be16(p);
            p += 2 + len;
            return hash_string({reinterpret_cast<const char*>(p - len), len});
        }
        case nbt::kByteArray: {
            h.u8v(14);
            for (u32 n = load_be32(p), i = 0; i < n; ++i) h.u8v(p[4 + i]);
            p += 4 + load_be32(p);
            return h.u8v(15).done();
        }
        case nbt::kIntArray: {
            const u32 n = load_be32(p);
            h.u8v(16);
            for (u32 i = 0; i < n; ++i) h.le32(load_be32(p + 4 + 4 * i));
            p += 4 + 4 * static_cast<usize>(n);
            return h.u8v(17).done();
        }
        case nbt::kLongArray: {
            const u32 n = load_be32(p);
            h.u8v(18);
            for (u32 i = 0; i < n; ++i) h.le64(load_be64(p + 4 + 8 * i));
            p += 4 + 8 * static_cast<usize>(n);
            return h.u8v(19).done();
        }
        case nbt::kList: {
            const u8 of = *p;
            const u32 n = load_be32(p + 1);
            p += 5;
            h.u8v(4);
            for (u32 i = 0; i < n; ++i) {
                if (of == kMixedList) {
                    const u8 own = *p++;
                    h.le32(hash_payload(own, p, passed));
                } else if (of == nbt::kCompound && p[0] != nbt::kEnd && load_be16(p + 1) == 0) {
                    // ListTag: {"": x} is how x travels in a list of compounds, and is x again once read. (What else begins with
                    // an entry named "" is a compound that has one, already hashed: a list in it may hold another such.)
                    const u8 own = p[0];
                    p += 3;
                    const std::pair<u32, u32> inner(hash_string({}), hash_payload(own, p, passed));
                    if (*p == nbt::kEnd) {
                        ++p;
                        h.le32(inner.second);
                    } else {
                        h.le32(hash_compound(p, passed, &inner));
                    }
                } else {
                    h.le32(hash_payload(of, p, passed));
                }
            }
            return h.u8v(5).done();
        }
        case nbt::kCompound: return hash_compound(p, passed);
        default: return h.u8v(1).done();  // HashOps.empty
    }
}

}  // namespace

u32 hash_tag(std::span<const u8> tag) {
    const u8* p = tag.data() + 1;
    return hash_payload(tag[0], p, false);
}

bool value_hash(u32 type, std::span<const u8> value, u32& hash) {
    if (!has_codec(type)) return false;  // (vanilla throws: TypedDataComponent.encodeValue has no codec to ask)
    thread_local base::ByteBuf tag;
    tag.clear();
    nbt::Writer w(tag);
    Reader in(value);
    hash_form = true;
    to(type, in, w, {});  // the type, an empty name, the payload
    hash_form = false;
    const u8* p = tag.data + 3;
    hash = hash_payload(tag.data[0], p, false);
    return true;
}

bool matches_hashed(const ItemStack& stack, std::span<const u8> hashed, u32* differs) {
    // (What a client sends is a HashMap and a HashSet: a type named twice counts once, its last hash.)
    u32 want[component::kCount];
    bool added[component::kCount] = {}, removed[component::kCount] = {};
    u32 added_count = 0, removed_count = 0;
    Reader r(hashed);
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        const u32 type = r.varint(), hash = r.be32();
        if (type >= component::kCount) return false;
        added_count += !added[type];
        added[type] = true;
        want[type] = hash;
    }
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        const u32 type = r.varint();
        if (type >= component::kCount) return false;
        removed_count += !removed[type];
        removed[type] = true;
    }
    if (!r.ok) return false;
    Patches& store = patches();
    const std::span<const Patches::Entry> entries =
        stack.patch() ? store.entries(stack.patch()) : std::span<const Patches::Entry>{};
    u32 own_removed = 0;
    for (const Patches::Entry& e : entries) {
        own_removed += e.removed;
        if (e.removed ? !removed[e.type] : !added[e.type]) return false;
    }
    if (own_removed != removed_count || entries.size() - own_removed != added_count) return false;
    if (entries.empty()) return true;
    const std::span<const u8> wire = store.wire(stack.patch());
    for (u32 i = 0; i < entries.size(); ++i) {
        const Patches::Entry& e = entries[i];
        if (e.removed) continue;
        u32 hash = e.hash;
        if (!e.hashed) {
            if (!value_hash(e.type, wire.subspan(e.off, e.len), hash)) return false;
            store.keep_hash(stack.patch(), i, hash);
        }
        if (hash != want[e.type]) {
            if (differs) *differs = e.type;
            return false;
        }
    }
    return true;
}

Verdict patch_from_nbt(Tag components, PatchId& out, bool partial) {
    out = 0;
    if (components.type != nbt::kCompound) return partial ? kOk : kBad;
    PatchBuilder patch;
    base::ByteBuf value;
    Verdict verdict = kOk;
    const nbt::ByName names(components);
    for (const Tag e : components.entries()) {
        if (!names.kept(e)) continue;  // a name twice: the last one counts
        // DataComponentPatch.PatchKey.CODEC: "type", or "!type" for one that is taken away.
        std::string key = nbt::to_utf8(e.name());
        const bool removed = key.starts_with('!');
        const u32 type = find_component(std::string_view(key).substr(removed));
        if (type == kNoComponent || transient(type)) {  // PatchKey.CODEC: "... is not a persistent component"
            if (partial) continue;
            return kBad;
        }
        if (removed) {
            patch.remove(type);  // (its value is Codec.EMPTY: anything)
            continue;
        }
        value.clear();
        const Verdict v = value_from_nbt(type, e, value, partial);
        if (v == kBad && partial) continue;
        if (v == kBad) return v;
        if (v == kNotRead) verdict = v;
        patch.set(type, {value.data, value.len});
    }
    return verdict == kOk ? patch.build(out) : verdict;
}

Verdict stack_from_nbt(Tag tag, ItemStack& out, bool partial) {
    out = {};
    if (tag.type != nbt::kCompound) return kBad;
    // ItemStack.MAP_CODEC: id (Item.CODEC: not air), count (1..99, 1 if left out), components.
    std::string name;
    if (!as_identifier(tag.get("id"), name)) return kBad;
    const u32 item = world::find_item(name);
    i32 count = 1;
    if (item == world::kNoId || item == 0) return kBad;
    if (const Tag said = tag.get("count"); said && !as_int_of<1, 99>(said, count)) {
        if (!partial) return kBad;
        count = 1;
    }
    PatchId patch = 0;
    if (const Tag components = tag.get("components")) {
        if (const Verdict v = patch_from_nbt(components, patch, partial); v != kOk) return v;
    }
    out = ItemStack(item, static_cast<u32>(count), sanitized(item, patch));
    return kOk;
}

// ---------------------------------------------------------------------------- what an item has of its own

namespace {

// Which components every item has, and of each where the generated table has its value: a tag. Four in five are the same as with
// the item before (its rarity, its stack size, no lore), and are kept once.
struct Defaults {
    struct Entry {
        u32 type : 8, value : 24;  // (in `tags`, and in `values`)
    };
    struct Tag {
        u32 type;
        std::span<const u8> bytes;
    };
    struct Value {
        bool read = false;
        base::ByteBuf bytes;
    };
    std::vector<u32> first;  // of item i: entries[first[i] .. first[i + 1])
    std::vector<Entry> entries;
    std::vector<Tag> tags;
    // A value is read from its tag when somebody first asks for it: of most nobody ever does. That may be any thread, and two at
    // once: both read it then, and one of the two is kept.
    std::unique_ptr<std::atomic<const Value*>[]> values;

    const Value& value(u32 i) const {
        std::atomic<const Value*>& place = values[i];
        if (const Value* v = place.load(std::memory_order_acquire); LIKELY(v)) return *v;
        auto fresh = std::make_unique<Value>();
        nbt::Doc doc;
        fresh->read = has_codec(tags[i].type) &&
                      doc.parse(tags[i].bytes, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                      value_from_nbt(tags[i].type, doc.root(), fresh->bytes) == kOk;
        if (!fresh->read) fresh->bytes.clear();
        const Value* there = nullptr;
        if (place.compare_exchange_strong(there, fresh.get(), std::memory_order_acq_rel, std::memory_order_acquire))
            there = fresh.release();
        return *there;
    }

    Defaults() {
        static_assert(component::kCount <= 256);
        Reader r(proto::item_defaults());
        std::vector<u32> last(component::kCount, ~0u);  // the tag of that type that came last
        while (r.remaining() > 0) {
            first.push_back(static_cast<u32>(entries.size()));
            for (u32 n = r.varint(); n > 0; --n) {
                const u32 type = r.varint(), len = r.varint();
                const std::span<const u8> tag = r.bytes(len);
                if (!r.ok || type >= component::kCount) std::abort();  // generated data is corrupt: refuse to start
                u32& at = last[type];
                if (at == ~0u || !std::ranges::equal(tag, tags[at].bytes)) {
                    at = static_cast<u32>(tags.size());
                    tags.push_back({type, tag});
                }
                entries.push_back({type, at});
            }
        }
        first.push_back(static_cast<u32>(entries.size()));
        values = std::make_unique<std::atomic<const Value*>[]>(tags.size());
    }
    ~Defaults() {
        for (usize i = 0; i < tags.size(); ++i) delete values[i].load(std::memory_order_relaxed);
    }
    Defaults(const Defaults&) = delete;
    Defaults& operator=(const Defaults&) = delete;
};

const Defaults& defaults() {
    static const Defaults table;
    return table;
}

}  // namespace

void load_defaults() { defaults(); }

Default default_of(u32 item, u32 type) {
    const Defaults& d = defaults();
    if (item + 1 >= d.first.size()) return {};
    for (u32 i = d.first[item]; i < d.first[item + 1]; ++i) {
        if (d.entries[i].type != type) continue;
        const Defaults::Value& v = d.value(d.entries[i].value);
        return {true, v.read, {v.bytes.data, v.bytes.len}};
    }
    return {};
}

bool contained_sizes_fit(const ItemStack& stack, u32& count, u32& max) {
    std::vector<Contained> stacks;
    for (const u32 type : {component::kContainer, component::kBundleContents, component::kChargedProjectiles}) {
        const Patches::Found held = effective(stack, type);
        if (held.state != Patches::State::kSet) continue;
        stacks.clear();
        contained(type, held.value, stacks);
        for (const Contained& c : stacks) {
            // ItemInstance.getMaxStackSize: the template's MAX_STACK_SIZE, its patch's or its item's, else 1.
            const Patches::Found size = find_nested(c.patch, component::kMaxStackSize);
            const Default of_item = default_of(c.item, component::kMaxStackSize);
            const std::span<const u8> value = size.state == Patches::State::kSet ? size.value : of_item.value;
            max = 1;
            if (size.state != Patches::State::kRemoved && !value.empty()) {
                Reader r(value);
                max = r.varint();
            }
            count = c.count;
            if (count > max) return false;
        }
    }
    return true;
}

bool valid_stack(const ItemStack& stack, std::string* why) {
    const auto no = [&](auto&&... said) {
        if (why) *why = (std::string() + ... + said);
        return false;
    };
    if (stack.damageable_and_stackable()) return no("Item cannot be both damageable and stackable");
    if (u32 held, most; stack.has_patch() && !contained_sizes_fit(stack, held, most))
        return no("Item stack with count of ", std::to_string(held), " was larger than maximum: ", std::to_string(most));
    if (stack.count() > stack.max_stack())
        return no("Item stack with stack size of ", std::to_string(stack.count()),
                  " was larger than maximum: ", std::to_string(stack.max_stack()));
    if (stack.has_patch() && broken(stack))
        return no("Item stack damage ", std::to_string(damage_value(stack)),
                  " was equal to or greater than maximum: ", std::to_string(max_damage(stack)));
    return true;
}

ItemStack stack_of(const Contained& c) {
    if (c.patch.size() == 2 && (c.patch[0] | c.patch[1]) == 0) {  // no patch, as nearly all: nothing to read
        const ItemStack plain(c.item, c.count);
        return plain.count() > plain.max_stack() || plain.damageable_and_stackable() ? ItemStack() : plain;
    }
    PatchId patch = 0;
    if (nested_patch(c.patch, patch) != kOk) return {};
    ItemStack stack(c.item, c.count, sanitized(c.item, patch));
    return valid_stack(stack) ? stack : ItemStack();
}

u32 unread_defaults() {
    const Defaults& d = defaults();
    u32 n = 0;
    for (u32 i = 0; i < d.tags.size(); ++i) n += has_codec(d.tags[i].type) && !d.value(i).read;
    return n;
}

Patches::Found effective(const ItemStack& stack, u32 type) {
    if (stack.patch()) {
        const Patches::Found f = patches().find(stack.patch(), type);
        if (f.state != Patches::State::kInherit) return f;
    }
    const Default d = default_of(stack.item(), type);
    return d.read ? Patches::Found{Patches::State::kSet, d.value} : Patches::Found{};
}

PatchId sanitized(u32 item, PatchId patch) {
    if (!patch) return 0;
    Patches& store = patches();
    bool changes = false;
    for (const Patches::Entry& e : store.entries(patch)) {
        const Default d = default_of(item, e.type);
        const std::span<const u8> value = store.wire(patch).subspan(e.off, e.len);
        changes |= e.removed
                       ? !d.has
                       : d.read && d.value.size() == value.size() && std::equal(value.begin(), value.end(), d.value.begin());
    }
    if (!changes) return patch;
    PatchBuilder kept;
    for (const Patches::Entry& e : store.entries(patch)) {
        const Default d = default_of(item, e.type);
        const std::span<const u8> value = store.wire(patch).subspan(e.off, e.len);
        if (e.removed) {
            if (d.has) kept.remove(e.type);
        } else if (!(d.read && d.value.size() == value.size() && std::equal(value.begin(), value.end(), d.value.begin()))) {
            kept.set(e.type, value);
        }
    }
    PatchId out = 0;
    kept.build(out);  // (smaller than the patch it comes from: it fits)
    store.release(patch);
    return out;
}

std::string computed_name_key(const ItemStack& stack, std::string* arg) {
    namespace it = proto::gen::item;
    const u32 item = stack.item();
    std::string key(world::item_text_key(item));
    if (item == it::kCompass)  // CompassItem.getName
        return effective(stack, component::kLodestoneTracker).state == Patches::State::kSet ? "item.minecraft.lodestone_compass"
                                                                                            : "";
    if (item == it::kPlayerHead) {  // PlayerHeadItem.getName: "<name>'s Head", if the profile has a name
        const Patches::Found profile = effective(stack, component::kProfile);
        if (profile.state != Patches::State::kSet) return {};
        Reader in(profile.value);
        if (in.u8v()) {
            in.bytes(16);
        } else if (!in.u8v()) {
            return {};
        }
        if (arg) *arg = take_str(in);
        return key + ".named";
    }
    if (item == it::kShield) {  // ShieldItem.getName
        const Patches::Found colour = effective(stack, component::kBaseColor);
        if (colour.state != Patches::State::kSet) return {};
        return key + "." + std::string(kDyes[colour.value[0]]);
    }
    if (item != it::kPotion && item != it::kSplashPotion && item != it::kLingeringPotion && item != it::kTippedArrow) return {};
    // PotionItem / TippedArrowItem.getName -> PotionContents.getName: the custom name, else the
    // potion's (Potion.name: the long and the strong one are named as the plain one), else "empty".
    const Patches::Found contents = effective(stack, component::kPotionContents);
    if (contents.state != Patches::State::kSet) return {};
    Reader in(contents.value);
    std::string suffix = "empty";
    if (in.u8v()) {
        std::string_view name = sreg::kPotionNames[in.varint()];
        name.remove_prefix(name.find(':') + 1);
        for (const std::string_view variant : {"long_", "strong_"})
            if (name.starts_with(variant)) name.remove_prefix(variant.size());
        suffix = name;
    }
    if (in.u8v()) in.be32();
    for (u32 effects = in.varint(); effects > 0; --effects) {
        in.varint();
        for (bool more = true; more;) {  // the details, and those of the effects hidden beneath
            in.varint();
            in.varint();
            in.u8v();
            in.u8v();
            in.u8v();
            more = in.u8v() != 0;
        }
    }
    if (in.u8v()) suffix = take_str(in);
    return key + ".effect." + suffix;
}

std::string book_title(const ItemStack& stack) {
    const Patches::Found book = effective(stack, component::kWrittenBookContent);
    if (book.state != Patches::State::kSet) return {};
    Reader in(book.value);
    const std::string_view title = take_str(in);
    // StringUtil.isBlank
    const bool blank = std::all_of(title.begin(), title.end(), [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); });
    return blank ? std::string() : std::string(title);
}

void patch_to_nbt(PatchId patch, nbt::Writer& w) {
    const Patches& store = patches();
    for (const Patches::Entry& e : store.entries(patch)) {
        if (transient(e.type)) continue;  // no Codec: no part of a tag
        if (e.removed) {
            std::string key = "!";
            key += component::kNames[e.type];
            w.begin_compound(key);
            w.end_compound();
        } else {
            value_to_nbt(e.type, store.wire(patch).subspan(e.off, e.len), w, component::kNames[e.type]);
        }
    }
}

void stack_to_nbt(const ItemStack& stack, nbt::Writer& w) {
    w.put_string("id", world::item_name(stack.item()));
    w.put_int("count", static_cast<i32>(stack.count()));
    if (!stack.patch()) return;
    w.begin_compound("components");
    patch_to_nbt(stack.patch(), w);
    w.end_compound();
}

Verdict template_from_nbt(Tag tag, base::ByteBuf& out, bool partial) {
    Out to{out, partial};
    return template_from(tag, to);
}
void template_to_nbt(std::span<const u8> value, nbt::Writer& w, std::string_view name) {
    Reader in(value.data(), value.size());
    w.begin_compound(name);
    template_to(in, w);
    w.end_compound();
}

void patch_to_wire_nbt(PatchId patch, base::ByteBuf& out) {
    base::ByteBuf plain;
    nbt::Writer w(plain);
    w.root(nbt::kCompound);
    if (patch) patch_to_nbt(patch, w);
    w.end_compound();
    nbt::Doc doc;
    doc.parse({plain.data, plain.len}, nbt::Form::kNameless, nbt::kTrusted);
    *out.reserve(1) = nbt::kCompound;
    ++out.len;
    nbt::write_map_order(doc.root(), out);
}

text::Result hover_components(Tag components, base::ByteBuf& out, bool partial) {
    PatchId patch = 0;
    switch (patch_from_nbt(components, patch, partial)) {
        case kOk: break;
        case kBad: return text::Result::kInvalid;
        default: return text::Result::kUnsupported;
    }
    base::ByteBuf tag;
    patch_to_wire_nbt(patch, tag);
    if (patch) patches().release(patch);
    out.append(tag.data + 1, tag.len - 1);  // the payload
    return text::Result::kOk;
}

}  // namespace item
