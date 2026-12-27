// SPDX-License-Identifier: GPL-3.0-or-later
// Predicates of stacks, places and entities, read and asked (server/items/predicates.hpp). From the 26.3 jar, each by its class:
//   net.minecraft.advancements.predicates: ItemPredicate, DataComponentMatchers, EnchantmentPredicate, MobEffectsPredicate,
//   CollectionPredicate (Contents, Counts), BlockPredicate, FluidPredicate, LightPredicate, LocationPredicate, NbtPredicate,
//   StatePropertiesPredicate, DistancePredicate, DamageSourcePredicate, TagPredicate, SlotsPredicate, FoodPredicate,
//   GameTypePredicate, InputPredicate, MinMaxBounds; .entity: EntityPredicate and all of EntitySubPredicates;
//   net.minecraft.core.component.predicates: DataComponentPredicates, SingleComponentItemPredicate, AnyValue;
//   DataComponentExactPredicate; HolderSetCodec, RegistryFixedCodec.
#include "server/items/predicates.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iterator>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/slot_range.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "server/commands/command.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/slot_source.hpp"
#include "server/records/stats.hpp"
#include "text/component.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using item::ItemStack;
using proto::BlockPos;
namespace component = item::component;
namespace gen = proto::gen;
namespace reg = proto::reg;
namespace sreg = proto::gen::static_registry;
namespace equip = item::equip;
using State = item::Patches::State;

// ---------------------------------------------------------------------------- names

std::string loot_name(nbt::Tag tag) {
    if (tag.type != nbt::kString) return {};
    const std::string text = nbt::to_utf8(tag.str());
    proto::Identifier id;
    if (!proto::parse_identifier(text, id)) return {};
    std::string full(id.ns);
    return full.append(":").append(id.path);
}
std::string_view plain_loot_name(std::string_view full) {
    constexpr std::string_view kSpace = "minecraft:";
    return full.starts_with(kSpace) ? full.substr(kSpace.size()) : std::string_view();
}

namespace {

template <class Names>
i32 index_of(const Names& names, std::string_view name) {
    i32 i = 0;
    for (const auto& n : names) {
        if (n == name) return i;
        ++i;
    }
    return -1;
}
i32 or_none(u32 id) { return id == world::kNoId ? -1 : static_cast<i32>(id); }

constexpr std::string_view kFluids[] = {"minecraft:empty", "minecraft:flowing_water", "minecraft:water", "minecraft:flowing_lava",
                                        "minecraft:lava"};
constexpr std::string_view kStructureKey = "minecraft:worldgen/structure";

struct Registry {
    std::string_view key;
    i32 (*find)(std::string_view name);
};
#define NAMES(names) [](std::string_view n) { return index_of(names, n); }
// ...of one that a data pack may add to: those there are in this run (proto/registries.hpp).
#define ADDED_TO(registry) \
    [](std::string_view n) { return static_cast<i32>(reg::find(reg::registries[reg::registry::kRegistry], n)); }
static_assert(static_cast<i32>(reg::kGone) == -1);
constexpr Registry kRegistries[] = {
    {"minecraft:item", [](std::string_view n) { return or_none(world::find_item(n)); }},
    {"minecraft:block", [](std::string_view n) { return or_none(world::find_block(n)); }},
    {"minecraft:entity_type", [](std::string_view n) { return or_none(world::find_entity_type(n)); }},
    {"minecraft:worldgen/biome", [](std::string_view n) { return or_none(world::find_biome(n)); }},
    // (With packs by the registry, and not by the rows of world generation: those are in place when all files are read, and a
    // trade that has a map to a structure of its pack's is one of them. Without a pack that registry has no names.)
    {kStructureKey,
     [](std::string_view n) {
         const reg::Registry& all = reg::registries[reg::worldgen_structure::kRegistry];
         return static_cast<i32>(all.names ? reg::find(all, n) : worldgen::find_structure(n));
     }},
    {"minecraft:fluid", NAMES(kFluids)},
    {"minecraft:enchantment", ADDED_TO(enchantment)},
    {"minecraft:potion", NAMES(sreg::kPotionNames)},
    {"minecraft:mob_effect", NAMES(sreg::kMobEffectNames)},
    {"minecraft:instrument", ADDED_TO(instrument)},
    {"minecraft:damage_type", ADDED_TO(damage_type)},
    {"minecraft:jukebox_song", ADDED_TO(jukebox_song)},
    {"minecraft:trim_material", ADDED_TO(trim_material)},
    {"minecraft:trim_pattern", ADDED_TO(trim_pattern)},
    {"minecraft:villager_type", NAMES(sreg::kVillagerTypeNames)},
    {"minecraft:world_clock", ADDED_TO(world_clock)},
    {"minecraft:map_decoration_type", NAMES(sreg::kMapDecorationTypeNames)},
    {"minecraft:attribute",
     [](std::string_view n) {
         for (u32 a = 0; a < gen::attribute::kCount; ++a)
             if (gen::attribute::kInfo[a].name == n) return static_cast<i32>(a);
         return -1;
     }},
};
#undef NAMES
#undef ADDED_TO

}  // namespace

i32 registry_entry(std::string_view registry, std::string_view name) {
    for (const Registry& r : kRegistries)
        if (r.key == registry) return name.empty() ? -1 : r.find(name);
    DCHECK(false);
    return -1;
}

bool read_entry(LootReading& r, nbt::Tag in, std::string_view key, std::string_view registry, u32& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return r.missing(key);
    const std::string name = loot_name(tag);
    const i32 id = registry_entry(registry, name);
    if (id < 0)
        return r.no_such(
            registry, name, false,
            "Unknown " + std::string(key) + " '" + (tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : name) + "'");
    out = static_cast<u32>(id);
    return true;
}

bool TagRead::is_another_in(const proto::Tags& now) const {
    const proto::Tags::Tag* const its = now.find(registry, name);
    return its ? !there || its->members != members : there;
}

bool read_entries(LootReading& r, nbt::Tag tag, std::string_view registry, proto::Tags::Use use, std::vector<u16>& out) {
    const auto one = [&](nbt::Tag t) {
        const std::string name = loot_name(t);
        const i32 id = registry_entry(registry, name);
        if (id < 0) return r.no_such(registry, name, false, "Unknown entry '" + name + "' of " + std::string(registry));
        out.push_back(static_cast<u16>(id));
        return true;
    };
    if (tag.type == nbt::kString && tag.str().starts_with('#')) {
        std::string name = nbt::to_utf8(tag.str()).substr(1);
        if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
        const proto::Tags& tags = proto::tags();
        const bool there = tags.find(registry, name) != nullptr;
        if (!there && !r.again) return r.no_such(registry, name, true, "Unknown tag '#" + name + "' of " + std::string(registry));
        if (const proto::Tags::Tag* const its = tags.find(registry, name, use))
            out.insert(out.end(), its->members.begin(), its->members.end());
        const auto is = [&](const TagRead& t) { return t.name == name && t.registry == registry; };
        if (r.tags && std::ranges::none_of(*r.tags, is)) {
            const proto::Tags::Tag* const last = tags.find(registry, name, proto::Tags::Use::kWalked);
            r.tags->push_back({std::string(registry), name, last ? last->members : std::vector<u32>(), there});
        }
        return true;
    }
    if (tag.type == nbt::kString) return one(tag);
    if (!tag.collection()) return r.no("Not a list of names of " + std::string(registry));
    for (const nbt::Tag t : tag.elements())
        if (!one(t)) return false;
    return true;
}

bool read_flag(LootReading& r, nbt::Tag in, std::string_view key, bool or_else, bool& out) {
    const nbt::Tag tag = in.get(key);
    out = or_else;
    if (!tag) return true;
    if (!tag.numeric()) return r.no("Not a boolean: " + std::string(key));
    out = tag.as_bool();
    return true;
}
bool read_flag(LootReading& r, nbt::Tag in, std::string_view key, i8& out) {
    out = -1;
    if (!in.get(key)) return true;
    bool v;
    if (!read_flag(r, in, key, false, v)) return false;
    out = v ? 1 : 0;
    return true;
}
bool read_string(LootReading& r, nbt::Tag in, std::string_view key, std::string& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return r.missing(key);
    if (tag.type != nbt::kString) return r.no("Not a string: " + std::string(key));
    out = nbt::to_utf8(tag.str());
    return true;
}
bool read_compound(LootReading& r, nbt::Tag tag, std::vector<u8>& out) {
    if (tag.type == nbt::kCompound) {
        const std::span<const u8> payload = tag.bytes();
        out.assign(1, nbt::kCompound);
        out.insert(out.end(), payload.begin(), payload.end());
        return true;
    }
    base::ByteBuf read;
    nbt::SnbtError wrong;
    if (tag.type != nbt::kString || !nbt::read_snbt_fully(nbt::to_utf8(tag.str()), read, wrong) || read.len == 0 ||
        read.data[0] != nbt::kCompound)
        return r.no("Not a compound tag");
    out.assign(read.data, read.data + read.len);
    return true;
}
bool read_component(LootReading& r, std::string_view name, nbt::Tag value, u32& type, std::vector<u8>& out) {
    type = item::find_component(name);
    if (type == item::kNoComponent || item::transient(type)) return r.no("Unknown component '" + std::string(name) + "'");
    base::ByteBuf read;
    const item::Verdict v = item::has_codec(type) ? item::value_from_nbt(type, value, read) : item::Verdict::kUnsupported;
    if (v == item::Verdict::kUnsupported) return r.not_yet("The component '" + std::string(name) + "'");
    if (v != item::Verdict::kOk) return r.no("Not a value of the component '" + std::string(name) + "'");
    out.assign(read.data, read.data + read.len);
    return true;
}

bool read_bounds(LootReading& r, nbt::Tag tag, bool whole, Bounds& out) {
    // "Codec.either(rangeCodec, numberCodec)": {min, max}, or one number for both
    const bool range = tag.type == nbt::kCompound;
    const nbt::Tag min = range ? tag.get("min") : tag, max = range ? tag.get("max") : tag;
    if ((min && !min.numeric()) || (max && !max.numeric())) return r.no("Not a range of numbers");
    const auto number = [&](nbt::Tag t) { return whole ? static_cast<double>(t.as_int()) : t.as_double(); };
    if (min) out.has_min = true, out.min = number(min);
    if (max) out.has_max = true, out.max = number(max);
    return !(min && max && out.min > out.max) || r.no("Swapped bounds in range");
}
bool read_bounds(LootReading& r, nbt::Tag in, std::string_view key, bool whole, Bounds& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    return read_bounds(r, tag, whole, out) || r.no(r.why + ": " + std::string(key));
}

// ---------------------------------------------------------------------------- what has components

bool StackComponents::get(u32 type, base::ByteBuf&, std::span<const u8>& value) const {
    const item::Patches::Found found = stack.empty() ? item::Patches::Found{} : item::effective(stack, type);
    value = found.value;
    return found.state == State::kSet;
}
bool StackComponents::has(u32 type) const {
    if (stack.empty()) return false;
    const State said = stack.has_patch() ? item::patches().find(stack.patch(), type).state : State::kInherit;
    return said == State::kSet || (said == State::kInherit && item::default_of(stack.item(), type).has);
}

namespace {
bool paid(LootWork* work, usize n) { return !work || work->pay(static_cast<i64>(n)); }
}  // namespace

bool ComponentsFilter::test(const Components& of, LootWork* work) const {
    base::ByteBuf scratch;
    std::span<const u8> value;
    for (const auto& [type, want] : exact) {  // "Objects.equals(expected.value(), actual)"
        scratch.clear();
        if (!paid(work, 1 + want.size() / 16) || !of.get(type, scratch, value) ||
            !std::equal(value.begin(), value.end(), want.begin(), want.end()))
            return false;
    }
    return std::all_of(partial.begin(), partial.end(), [&](const ComponentTest& t) { return t.matches(of, work); });
}

bool read_exact_components(LootReading& r, nbt::Tag map, ComponentsFilter& out) {
    if (map.type != nbt::kCompound) return r.no("Not a map of components");
    const nbt::ByName names(map);
    for (const nbt::Tag t : map.entries()) {
        if (!names.kept(t)) continue;
        u32 type;
        std::vector<u8> value;
        if (!read_component(r, nbt::to_utf8(t.name()), t, type, value)) return false;
        out.exact.emplace_back(static_cast<u16>(type), std::move(value));
    }
    return true;
}
bool read_partial_components(LootReading& r, nbt::Tag map, ComponentsFilter& out) {
    if (map.type != nbt::kCompound) return r.no("Not a map of predicates");
    const nbt::ByName names(map);
    for (const nbt::Tag t : map.entries()) {
        if (!names.kept(t)) continue;
        const std::string key = nbt::to_utf8(t.name());
        ComponentTest& test = out.partial.emplace_back();
        if (!component_test_named(key, test)) return r.no("Unknown predicate of a component '" + key + "'");
        if (!read_component_test(r, t, test)) return false;
    }
    return true;
}
bool read_components_filter(LootReading& r, nbt::Tag in, ComponentsFilter& out) {
    const nbt::Tag exact = in.get("components"), partial = in.get("predicates");
    return (!exact || read_exact_components(r, exact, out)) && (!partial || read_partial_components(r, partial, out));
}

bool ItemFilter::test(const ItemStack& stack, i32 n, LootWork* work) const {
    if (!paid(work, 1)) return false;
    if (!any_item && !std::binary_search(items.begin(), items.end(), static_cast<u16>(stack.item()))) return false;
    return count.matches(n) && (components.empty() || components.test(StackComponents(stack), work));
}
bool read_item_filter(LootReading& r, nbt::Tag tag, ItemFilter& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (tag.type != nbt::kCompound) return r.no("Not an item filter");
    if (const nbt::Tag items = tag.get("items")) {
        out.any_item = false;
        if (!read_entries(r, items, "minecraft:item", proto::Tags::Use::kAsked, out.items)) return false;
        std::sort(out.items.begin(), out.items.end());
    }
    return read_bounds(r, tag, "count", true, out.count) && read_components_filter(r, tag, out.components);
}

bool EffectsFilter::Each::matches(const EffectFacts& e) const {
    return amplifier.matches(e.amplifier) && duration.matches(e.duration) && (ambient < 0 || (ambient != 0) == e.ambient) &&
           (visible < 0 || (visible != 0) == e.visible);
}
bool read_effects_filter(LootReading& r, nbt::Tag tag, EffectsFilter& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a map of effects");
    const nbt::ByName names(tag);
    for (const nbt::Tag t : tag.entries()) {
        if (!names.kept(t)) continue;
        std::string name = nbt::to_utf8(t.name());
        if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
        const i32 id = registry_entry("minecraft:mob_effect", name);
        if (id < 0) return r.no("Unknown effect '" + name + "'");
        if (t.type != nbt::kCompound) return r.no("Not a predicate of an effect");
        EffectsFilter::Each& e = out.each.emplace_back();
        e.effect = static_cast<u16>(id);
        if (!read_bounds(r, t, "amplifier", true, e.amplifier) || !read_bounds(r, t, "duration", true, e.duration) ||
            !read_flag(r, t, "ambient", e.ambient) || !read_flag(r, t, "visible", e.visible))
            return false;
    }
    return true;
}

bool EnchantmentFilter::contained_in(std::span<const std::pair<u16, u8>> has) const {
    if (!any_enchantment) {
        for (const u16 e : enchantments)
            for (const auto& [id, level] : has)
                if (id == e && level != 0 && levels.matches(level)) return true;
        return false;
    }
    if (levels.any()) return !has.empty();
    return std::any_of(has.begin(), has.end(), [&](const auto& e) { return levels.matches(e.second); });
}

// ---------------------------------------------------------------------------- predicates of one component

namespace {

using Test = ComponentTest;

constexpr struct {
    std::string_view name;
    Test::Kind kind;
    u32 type;
} kTests[] = {
    {"minecraft:damage", Test::kDamage, component::kDamage},
    {"minecraft:enchantments", Test::kEnchantments, component::kEnchantments},
    {"minecraft:stored_enchantments", Test::kEnchantments, component::kStoredEnchantments},
    {"minecraft:potion_contents", Test::kPotions, component::kPotionContents},
    {"minecraft:custom_data", Test::kCustomData, component::kCustomData},
    {"minecraft:container", Test::kStacks, component::kContainer},
    {"minecraft:bundle_contents", Test::kStacks, component::kBundleContents},
    {"minecraft:firework_explosion", Test::kFireworkExplosion, component::kFireworkExplosion},
    {"minecraft:fireworks", Test::kFireworks, component::kFireworks},
    {"minecraft:writable_book_content", Test::kWritableBook, component::kWritableBookContent},
    {"minecraft:written_book_content", Test::kWrittenBook, component::kWrittenBookContent},
    {"minecraft:attribute_modifiers", Test::kAttributeModifiers, component::kAttributeModifiers},
    {"minecraft:trim", Test::kTrim, component::kTrim},
    {"minecraft:jukebox_playable", Test::kJukeboxPlayable, component::kJukeboxPlayable},
    {"minecraft:villager/variant", Test::kVillagerVariant, component::kVillagerVariant},
};
constexpr std::string_view kShapes[] = {"small_ball", "large_ball", "star", "creeper", "burst"};  // FireworkExplosion.Shape
constexpr std::string_view kOperations[] = {"add_value", "add_multiplied_base", "add_multiplied_total"};
// EquipmentSlotGroup, by its id
constexpr std::string_view kSlotGroups[] = {"any",   "mainhand", "offhand", "hand", "feet",  "legs",
                                            "chest", "head",     "armor",   "body", "saddle"};

template <usize N>
bool read_word(LootReading& r, nbt::Tag in, std::string_view key, const std::string_view (&words)[N], i8& out) {
    if (!in.get(key)) return true;
    std::string word;
    if (!read_string(r, in, key, word)) return false;
    const i32 at = index_of(words, word);
    if (at < 0) return r.no("Unknown " + std::string(key) + " '" + word + "'");
    out = static_cast<i8>(at);
    return true;
}
bool read_shape(LootReading& r, nbt::Tag tag, Test::Part& out) {  // FireworkExplosionPredicate.FireworkPredicate
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of a firework explosion");
    return read_word(r, tag, "shape", kShapes, out.shape) && read_flag(r, tag, "has_twinkle", out.twinkle) &&
           read_flag(r, tag, "has_trail", out.trail);
}

bool read_part(LootReading& r, nbt::Tag tag, Test::Kind of, Test::Part& out) {
    switch (of) {
        case Test::kStacks: return read_item_filter(r, tag, out.item.emplace_back());
        case Test::kPotions: return read_effects_filter(r, tag, out.effects);
        case Test::kFireworks: return read_shape(r, tag, out);
        case Test::kWritableBook: {
            if (tag.type != nbt::kString) return r.no("Not a page");
            const std::string page = nbt::to_utf8(tag.str());
            out.page.assign(page.begin(), page.end());
            return true;
        }
        case Test::kWrittenBook: {
            base::ByteBuf text;
            if (text::transcode(tag, text) != text::Result::kOk) return r.no("Not a text component");
            out.page.assign(text.data, text.data + text.len);
            return true;
        }
        default: {  // AttributeModifiersPredicate.EntryPredicate
            if (tag.type != nbt::kCompound) return r.no("Not a predicate of an attribute modifier");
            if (const nbt::Tag attribute = tag.get("attribute")) {
                out.any_attribute = false;
                if (!read_entries(r, attribute, "minecraft:attribute", proto::Tags::Use::kAsked, out.attributes)) return false;
            }
            if (const nbt::Tag id = tag.get("id")) {
                out.any_id = false;
                out.id = loot_name(id);
                if (out.id.empty()) return r.no("Not an identifier: id");
            }
            return read_bounds(r, tag, "amount", false, out.amount) &&
                   read_word(r, tag, "operation", kOperations, out.operation) && read_word(r, tag, "slot", kSlotGroups, out.slot);
        }
    }
}

bool read_collection(LootReading& r, nbt::Tag in, std::string_view key, Test::Kind of, Test::Collection& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of several: " + std::string(key));
    out.asked = true;
    if (const nbt::Tag contains = tag.get("contains")) {
        if (!contains.collection()) return r.no("Not a list: contains");
        out.has_contains = true;
        for (const nbt::Tag t : contains.elements())
            if (!read_part(r, t, of, out.contains.emplace_back())) return false;
    }
    if (const nbt::Tag counts = tag.get("count")) {
        if (!counts.collection()) return r.no("Not a list: count");
        out.has_counts = true;
        for (const nbt::Tag t : counts.elements()) {
            const nbt::Tag test = t.type == nbt::kCompound ? t.get("test") : nbt::Tag{};
            const nbt::Tag count = t.type == nbt::kCompound ? t.get("count") : nbt::Tag{};
            if (!test || !count) return r.missing(test ? "count" : "test");
            auto& [part, so_many] = out.counts.emplace_back();
            if (!read_part(r, test, of, part) || !read_bounds(r, count, true, so_many)) return false;
        }
    }
    out.has_size = static_cast<bool>(tag.get("size"));
    return read_bounds(r, tag, "size", true, out.size);
}

// CollectionPredicate.test, of `n` things: `is(part, i)`.
template <class Is>
bool holds_of(const Test::Collection& c, usize n, LootWork* work, Is&& is) {
    // (Each has been taken out of the component, and each is asked about for each test.)
    if (!paid(work, 2 * n + (c.contains.size() + c.counts.size()) * (1 + n / 8))) return false;
    if (!c.asked) return true;
    // CollectionContentsPredicate: each of the tests is of one of them.
    const auto some = [&](const Test::Part& p) {
        for (usize i = 0; i < n; ++i)
            if (is(p, i)) return true;
        return false;
    };
    if (c.has_contains && !std::all_of(c.contains.begin(), c.contains.end(), some)) return false;
    if (c.has_counts)
        for (const auto& [part, so_many] : c.counts) {
            i32 of = 0;
            for (usize i = 0; i < n; ++i) of += is(part, i);
            if (!so_many.matches(of)) return false;
        }
    return !c.has_size || c.size.matches(static_cast<double>(n));
}

struct Explosion {
    i8 shape;
    bool trail, twinkle;
};
Explosion explosion_of(proto::Reader& in) {
    Explosion e{};
    e.shape = static_cast<i8>(in.varint());
    for (int list = 0; list < 2; ++list) in.bytes(in.varint() * 4);
    e.trail = in.u8v() != 0, e.twinkle = in.u8v() != 0;
    return e;
}
bool is_shape(const Test::Part& p, const Explosion& e) {
    return (p.shape < 0 || p.shape == e.shape) && (p.twinkle < 0 || (p.twinkle != 0) == e.twinkle) &&
           (p.trail < 0 || (p.trail != 0) == e.trail);
}
bool in_set(const std::vector<u16>& set, u32 id) { return std::find(set.begin(), set.end(), id) != set.end(); }

// MobEffectsPredicate.test(MobEffectInstance)
bool of_effect(const EffectsFilter& f, const EffectFacts& e) {
    const auto at = std::find_if(f.each.begin(), f.each.end(), [&](const auto& x) { return x.effect == e.id; });
    return at != f.each.end() && at->matches(e);
}

constexpr u32 kAnyLength = ~0u;  // (of a string in a value that is kept: it is as long as it is)

struct Modifier {
    u32 attribute, operation, slot;
    std::string id;
    double amount;
};

// A tag that lies in a value: its type and all of it. (What a value holds has been read before.)
std::span<const u8> tag_in(proto::Reader& in) {
    nbt::Doc doc;
    const std::span<const u8> rest(in.p, in.remaining());
    if (doc.parse(rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        in.ok = false;
        return {};
    }
    return in.bytes(doc.size());
}

}  // namespace

std::span<const std::string_view> component_test_names() {
    static const std::vector<std::string_view> names = [] {
        std::vector<std::string_view> all;
        for (const auto& t : kTests) all.push_back(t.name);
        return all;
    }();
    return names;
}

bool component_test_named(std::string_view name, ComponentTest& out) {
    std::string full(name);
    if (full.find(':') == std::string::npos) full.insert(0, "minecraft:");
    for (const auto& t : kTests) {
        if (t.name != full) continue;
        out.kind = t.kind, out.type = t.type;
        return true;
    }
    out.kind = Test::kHas;
    out.type = item::find_component(full);
    return out.type != item::kNoComponent;
}

bool read_component_test(LootReading& r, nbt::Tag tag, ComponentTest& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (out.kind == Test::kCustomData) return read_compound(r, tag, out.tag);  // NbtPredicate.CODEC
    if (out.kind == Test::kVillagerVariant) {
        out.any[0] = false;
        return read_entries(r, tag, "minecraft:villager_type", proto::Tags::Use::kAsked, out.set[0]);
    }
    if (out.kind == Test::kEnchantments) {
        if (!tag.collection()) return r.no("Not a list of predicates of enchantments");
        for (const nbt::Tag t : tag.elements()) {
            if (t.type != nbt::kCompound) return r.no("Not a predicate of an enchantment");
            EnchantmentFilter& e = out.enchantments.emplace_back();
            if (const nbt::Tag of = t.get("enchantments")) {
                e.any_enchantment = false;
                if (!read_entries(r, of, "minecraft:enchantment", proto::Tags::Use::kWalked, e.enchantments)) return false;
            }
            if (!read_bounds(r, t, "levels", true, e.levels)) return false;
        }
        return true;
    }
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of a component");
    const auto set = [&](std::string_view key, std::string_view registry, u32 i,
                         proto::Tags::Use use = proto::Tags::Use::kAsked) {
        const nbt::Tag of = tag.get(key);
        if (!of) return true;
        out.any[i] = false;
        return read_entries(r, of, registry, use, out.set[i]);
    };
    switch (out.kind) {
        case Test::kDamage: return read_bounds(r, tag, "durability", true, out.a) && read_bounds(r, tag, "damage", true, out.b);
        case Test::kPotions:
            return set("potions", "minecraft:potion", 0) && read_collection(r, tag, "effects", out.kind, out.all);
        case Test::kStacks: return read_collection(r, tag, "items", out.kind, out.all);
        case Test::kFireworkExplosion: return read_shape(r, tag, out.one);
        case Test::kFireworks:
            return read_collection(r, tag, "explosions", out.kind, out.all) &&
                   read_bounds(r, tag, "flight_duration", true, out.a);
        case Test::kWritableBook: return read_collection(r, tag, "pages", out.kind, out.all);
        case Test::kWrittenBook:
            out.has_author = static_cast<bool>(tag.get("author")), out.has_title = static_cast<bool>(tag.get("title"));
            return read_collection(r, tag, "pages", out.kind, out.all) &&
                   (!out.has_author || read_string(r, tag, "author", out.author)) &&
                   (!out.has_title || read_string(r, tag, "title", out.title)) &&
                   read_bounds(r, tag, "generation", true, out.a) && read_flag(r, tag, "resolved", out.resolved);
        case Test::kAttributeModifiers: return read_collection(r, tag, "modifiers", out.kind, out.all);
        case Test::kTrim: return set("material", "minecraft:trim_material", 0) && set("pattern", "minecraft:trim_pattern", 1);
        case Test::kJukeboxPlayable:  // (this one goes through its songs)
            return set("song", "minecraft:jukebox_song", 0, proto::Tags::Use::kWalked);
        default: return true;  // AnyValue: Unit.CODEC, any map
    }
}

bool ComponentTest::matches(const Components& of, LootWork* work) const {
    if (!paid(work, 2)) return false;
    if (kind == kHas) return of.has(type);
    base::ByteBuf scratch;
    std::span<const u8> value;
    const bool there = of.get(type, scratch, value);
    if (!paid(work, (value.size() + tag.size()) / 16)) return false;
    if (kind == kCustomData) {  // "components.getOrDefault(CUSTOM_DATA, EMPTY).matchedBy(tag)"
        constexpr u8 kEmpty[] = {nbt::kCompound, nbt::kEnd};
        nbt::Doc want, has;
        return want.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
               has.parse(there ? value : std::span<const u8>(kEmpty), nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
               nbt::matches(want.root(), has.root(), true);
    }
    if (!there) return false;
    proto::Reader in(value);
    switch (kind) {
        case kDamage: {
            const i32 damage = static_cast<i32>(in.varint());
            base::ByteBuf more;
            std::span<const u8> most;
            i32 max = 0;
            if (of.get(component::kMaxDamage, more, most)) max = static_cast<i32>(proto::Reader(most).varint());
            return a.matches(java_sub(max, damage)) && b.matches(damage);
        }
        case kEnchantments: {
            std::vector<std::pair<u16, u8>> has;
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                const u32 id = in.varint();
                has.emplace_back(static_cast<u16>(id), static_cast<u8>(in.varint()));
            }
            return paid(work, has.size() + enchantments.size()) &&
                   std::all_of(enchantments.begin(), enchantments.end(),
                               [&](const EnchantmentFilter& e) { return e.contained_in(has); });
        }
        case kPotions: {
            std::vector<EffectFacts> effects;
            const bool some = in.u8v() != 0;
            const u32 potion = some ? in.varint() : 0;
            if (!any[0] && (!some || !in_set(set[0], potion))) return false;
            if (!all.asked) return true;
            if (some && potion < gen::effect::kPotionCount) {
                const gen::effect::Potion& p = gen::effect::kPotions[potion];
                for (u32 i = 0; i < p.count; ++i) {
                    const auto& e = gen::effect::kPotionEffects[p.first + i];
                    effects.push_back({e.effect, e.amplifier, e.duration, (e.flags & 1) != 0, (e.flags & 2) != 0});
                }
            }
            if (in.u8v()) in.be32();
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                EffectFacts e;
                e.id = in.varint(), e.amplifier = static_cast<i32>(in.varint()), e.duration = static_cast<i32>(in.varint());
                e.ambient = in.u8v() != 0, e.visible = in.u8v() != 0;
                in.u8v(), in.u8v();  // (its icon, and what lies under it: not kept)
                effects.push_back(e);
            }
            return holds_of(all, effects.size(), work, [&](const Part& p, usize i) { return of_effect(p.effects, effects[i]); });
        }
        case kStacks: {
            std::vector<item::Contained> held;
            item::contained(type, value, held);
            std::vector<ItemStack> stacks;
            for (const item::Contained& c : held) stacks.push_back(item::stack_of(c));
            return holds_of(all, stacks.size(), work, [&](const Part& p, usize i) { return p.item[0].test(stacks[i], work); });
        }
        case kFireworkExplosion: return is_shape(one, explosion_of(in));
        case kFireworks: {
            const i32 flight = static_cast<i32>(in.varint());
            std::vector<Explosion> each;
            for (u32 n = in.varint(); n > 0 && in.ok; --n) each.push_back(explosion_of(in));
            return holds_of(all, each.size(), work, [&](const Part& p, usize i) { return is_shape(p, each[i]); }) &&
                   a.matches(flight);
        }
        case kWritableBook: {
            std::vector<std::string_view> pages;
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                pages.push_back(in.str(kAnyLength));
                if (in.u8v()) in.str(kAnyLength);
            }
            return holds_of(all, pages.size(), work, [&](const Part& p, usize i) {
                return std::equal(p.page.begin(), p.page.end(), pages[i].begin(), pages[i].end(),
                                  [](u8 x, char y) { return x == static_cast<u8>(y); });
            });
        }
        case kWrittenBook: {
            const std::string_view its_title = in.str(kAnyLength);
            if (in.u8v()) in.str(kAnyLength);
            const std::string_view its_author = in.str(kAnyLength);
            const i32 generation = static_cast<i32>(in.varint());
            std::vector<std::span<const u8>> pages;
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                pages.push_back(tag_in(in));
                if (in.u8v()) tag_in(in);
            }
            const bool is_resolved = in.u8v() != 0;
            return (!has_author || author == its_author) && (!has_title || title == its_title) && a.matches(generation) &&
                   (resolved < 0 || (resolved != 0) == is_resolved) &&
                   holds_of(all, pages.size(), work, [&](const Part& p, usize i) {
                       return std::equal(p.page.begin(), p.page.end(), pages[i].begin(), pages[i].end());
                   });
        }
        case kAttributeModifiers: {
            std::vector<Modifier> each;
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                Modifier m;
                m.attribute = in.varint();
                m.id = in.str(kAnyLength);
                m.amount = in.f64();
                m.operation = in.varint(), m.slot = in.varint();
                if (in.varint() == 2) tag_in(in);  // ItemAttributeModifiers.Display: an override has a text
                each.push_back(std::move(m));
            }
            return holds_of(all, each.size(), work, [&](const Part& p, usize i) {
                const Modifier& m = each[i];
                return (p.any_attribute || in_set(p.attributes, m.attribute)) && (p.any_id || p.id == m.id) &&
                       p.amount.matches(m.amount) && (p.operation < 0 || static_cast<u32>(p.operation) == m.operation) &&
                       (p.slot < 0 || static_cast<u32>(p.slot) == m.slot);
            });
        }
        case kTrim: {  // ArmorTrim: two holders, each a number and one
            const u32 material = in.varint() - 1, pattern = in.varint() - 1;
            return (any[0] || in_set(set[0], material)) && (any[1] || in_set(set[1], pattern));
        }
        case kJukeboxPlayable: return any[0] || in_set(set[0], in.varint() - 1);
        case kVillagerVariant: return in_set(set[0], in.varint());
        default: return false;
    }
}

// ---------------------------------------------------------------------------- places

namespace {

bool read_state(LootReading& r, nbt::Tag in, StateFilter& out) {
    const nbt::Tag tag = in.get("state");
    if (!tag) return true;
    if (tag.type != nbt::kCompound) return r.no("Not a map of properties: state");
    const nbt::ByName names(tag);
    for (const nbt::Tag t : tag.entries()) {
        if (!names.kept(t)) continue;
        StateFilter::Each& e = out.each.emplace_back();
        e.name = nbt::to_utf8(t.name());
        e.exact = t.type == nbt::kString;
        if (e.exact) {
            e.value = nbt::to_utf8(t.str());
            continue;
        }
        if (t.type != nbt::kCompound) return r.no("Not the value of a property: " + e.name);
        e.has_min = static_cast<bool>(t.get("min")), e.has_max = static_cast<bool>(t.get("max"));
        if ((e.has_min && !read_string(r, t, "min", e.min)) || (e.has_max && !read_string(r, t, "max", e.max))) return false;
    }
    return true;
}

// Property.getValue, and what compareTo makes of two of its values: their places in this order. Less than nought: it has none
// of that name. (`value`: of a number, anything Integer.parseInt reads as it.) That is the order they are written down in, but of
// a Direction's: BlockStateProperties.FACING has them as north, east, south, west, up, down, and an enum compares its ordinals.
template <class Values>
i32 place_of(const Values& values, std::string_view value) {
    static constexpr std::string_view kDirections[] = {"down", "up", "north", "south", "west", "east"};
    const auto direction = [](std::string_view s) { return std::find(std::begin(kDirections), std::end(kDirections), s); };
    if (std::all_of(values.begin(), values.end(), [&](std::string_view v) { return direction(v) != std::end(kDirections); }))
        return std::find(values.begin(), values.end(), value) == values.end()
                   ? -1
                   : static_cast<i32>(direction(value) - std::begin(kDirections));
    const auto number = [](std::string_view s, i32& n) {
        if (s.starts_with('+')) s.remove_prefix(1);
        const auto end = std::from_chars(s.data(), s.data() + s.size(), n);
        return !s.empty() && end.ec == std::errc() && end.ptr == s.data() + s.size();
    };
    for (usize i = 0; i < values.size(); ++i) {
        i32 has, want;
        if (values[i] == value || (number(values[i], has) && number(value, want) && has == want)) {
            if (values.size() == 2 && (values[i] == "true" || values[i] == "false")) return values[i] == "true";
            return static_cast<i32>(i);
        }
    }
    return -1;
}
template <class Values>
bool matches_value(const StateFilter::Each& e, const Values& values, std::string_view now) {
    const i32 is = place_of(values, now);
    if (e.exact) return place_of(values, e.value) == is;
    const i32 min = e.has_min ? place_of(values, e.min) : 0, max = e.has_max ? place_of(values, e.max) : INT32_MAX;
    return min >= 0 && max >= 0 && is >= min && is <= max;
}

}  // namespace

bool StateFilter::matches(world::BlockState state) const {
    if (each.empty()) return true;
    const u32 block = world::block_of(state), offset = state - world::block_info(block).first_state;
    for (const Each& e : each) {
        bool is = false;
        for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
            const world::BlockProperty p = world::block_property(block, i);
            if (p.name != e.name) continue;
            is = matches_value(e, p.values, p.values[offset / p.stride % p.values.size()]);
            break;
        }
        if (!is) return false;
    }
    return true;
}

bool BlockFilter::matches_state(world::BlockState s) const {
    return (any_block || std::binary_search(blocks.begin(), blocks.end(), static_cast<u16>(world::block_of(s)))) &&
           state.matches(s);
}

namespace {

struct BlockComponents final : Components {
    BlockComponents(LootLevel& l, BlockPos p) : level(l), pos(p) {}
    bool get(u32 type, base::ByteBuf& scratch, std::span<const u8>& value) const override {
        const usize at = scratch.len;
        if (!level.block_component(pos, type, scratch)) return false;
        value = {scratch.data + at, scratch.len - at};
        return true;
    }
    bool has(u32 type) const override {
        base::ByteBuf scratch;
        return level.block_component(pos, type, scratch);
    }
    LootLevel& level;
    BlockPos pos;
};
struct EntityComponents final : Components {
    EntityComponents(LootLevel& l, u32 w) : level(l), who(w) {}
    bool get(u32 type, base::ByteBuf& scratch, std::span<const u8>& value) const override {
        const usize at = scratch.len;
        if (!level.entity_component(who, type, scratch)) return false;
        value = {scratch.data + at, scratch.len - at};
        return true;
    }
    bool has(u32 type) const override {
        base::ByteBuf scratch;
        return level.entity_component(who, type, scratch);
    }
    LootLevel& level;
    u32 who;
};

bool tag_matches(LootLevel& level, std::span<const u8> want, const nbt::Doc* has) {  // NbtPredicate.matches(Tag)
    nbt::Doc asked;
    return has && level.work->pay(cost::kName + cost::of_bytes(want.size())) &&
           asked.parse(want, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           nbt::matches(asked.root(), has->root(), true);
}

}  // namespace

const nbt::Doc* LootLevel::saved(bool block, u32 who, BlockPos pos) {
    if (keeps)
        for (const auto& s : saved_)
            if (s->block == block && s->who == who && s->pos == pos) return s->there ? &s->doc : nullptr;
    if (!keeps) saved_.clear();
    auto s = std::make_unique<Kept>();
    s->block = block, s->who = who, s->pos = pos;
    s->there = (block ? block_tag(pos, s->bytes) : entity_tag(who, s->bytes)) &&
               s->doc.parse({s->bytes.data, s->bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
    // (What there was no money for is not known to be nothing.)
    if (work->spent) return nullptr;
    const Kept& now = *saved_.emplace_back(std::move(s));
    return now.there ? &now.doc : nullptr;
}
const nbt::Doc* LootLevel::saved(u32 who) { return saved(false, who, {}); }
const nbt::Doc* LootLevel::saved(BlockPos pos) { return saved(true, 0, pos); }

bool BlockFilter::matches_entity(LootLevel& level, BlockPos pos, bool there) const {
    if (has_nbt) {
        if (!there || !tag_matches(level, nbt, level.saved(pos))) return false;
    }
    return components.empty() || (there && components.test(BlockComponents(level, pos), level.work));
}
bool BlockFilter::matches(LootLevel& level, BlockPos pos) const {
    if (!level.work->pay(1 + static_cast<i64>(state.each.size())) || !level.loaded(pos) || !matches_state(level.state(pos)))
        return false;
    return !asks_the_entity() || matches_entity(level, pos, level.block_entity(pos));
}

bool read_block_filter(LootReading& r, nbt::Tag tag, BlockFilter& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of a block");
    if (const nbt::Tag blocks = tag.get("blocks")) {
        out.any_block = false;
        if (!read_entries(r, blocks, "minecraft:block", proto::Tags::Use::kAsked, out.blocks)) return false;
        std::sort(out.blocks.begin(), out.blocks.end());
    }
    const nbt::Tag its = tag.get("nbt");
    out.has_nbt = static_cast<bool>(its);
    return read_state(r, tag, out.state) && (!its || read_compound(r, its, out.nbt)) &&
           read_components_filter(r, tag, out.components);
}

bool read_location_filter(LootReading& r, nbt::Tag tag, LocationFilter& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of a place");
    if (const nbt::Tag position = tag.get("position")) {
        if (position.type != nbt::kCompound) return r.no("Not a position");
        if (!read_bounds(r, position, "x", false, out.position[0]) || !read_bounds(r, position, "y", false, out.position[1]) ||
            !read_bounds(r, position, "z", false, out.position[2]))
            return false;
    }
    if (const nbt::Tag biomes = tag.get("biomes")) {
        out.any_biome = false;
        if (!read_entries(r, biomes, "minecraft:worldgen/biome", proto::Tags::Use::kAsked, out.biomes)) return false;
    }
    if (const nbt::Tag structures = tag.get("structures")) {
        out.any_structure = false;
        if (!read_entries(r, structures, kStructureKey, proto::Tags::Use::kAsked, out.structures)) return false;
    }
    if (const nbt::Tag dimension = tag.get("dimension")) {
        out.any_dimension = false;
        out.dimension = loot_name(dimension);
        if (out.dimension.empty()) return r.no("Not the name of a dimension");
    }
    if (!read_flag(r, tag, "smokey", out.smokey) || !read_flag(r, tag, "can_see_sky", out.sees_sky)) return false;
    if (const nbt::Tag light = tag.get("light")) {
        out.has_light = true;
        if (light.type != nbt::kCompound) return r.no("Not a predicate of light");
        if (!read_bounds(r, light, "light", true, out.light)) return false;
    }
    if (const nbt::Tag block = tag.get("block"))
        if (!read_block_filter(r, block, out.block.emplace_back())) return false;
    if (const nbt::Tag fluid = tag.get("fluid")) {
        if (fluid.type != nbt::kCompound) return r.no("Not a predicate of a fluid");
        FluidFilter& f = out.fluid.emplace_back();
        if (const nbt::Tag fluids = fluid.get("fluids")) {
            f.any_fluid = false;
            if (!read_entries(r, fluids, "minecraft:fluid", proto::Tags::Use::kAsked, f.fluids)) return false;
        }
        if (!read_state(r, fluid, f.state)) return false;
    }
    return true;
}

bool LocationFilter::matches(LootLevel& level, double x, double y, double z) const {
    if (!level.work->pay(2 + static_cast<i64>(biomes.size() / 16))) return false;
    if (!position[0].matches(x) || !position[1].matches(y) || !position[2].matches(z)) return false;
    if (!any_dimension && dimension != level.dimension()) return false;
    const BlockPos pos{proto::floor_int(x), proto::floor_int(y), proto::floor_int(z)};
    const bool loaded = level.loaded(pos);
    if (!any_biome && (!loaded || !in_set(biomes, level.biome(pos)))) return false;
    if (!any_structure && (!loaded || !level.in_structure(pos, structures))) return false;
    if (smokey >= 0 && (!loaded || (smokey != 0) != level.smoky(pos))) return false;
    if (has_light && (!loaded || !light.matches(level.light(pos)))) return false;
    if (!block.empty() && !block[0].matches(level, pos)) return false;
    if (!fluid.empty()) {
        if (!loaded) return false;
        i32 amount = 0;
        bool falling = false;
        const u32 is = level.fluid(pos, amount, falling);
        const FluidFilter& f = fluid[0];
        if (!f.any_fluid && !in_set(f.fluids, is)) return false;
        // FlowingFluid: "falling" of any, "level" of one that flows; of no fluid neither.
        static constexpr std::array<std::string_view, 8> kLevels = {"1", "2", "3", "4", "5", "6", "7", "8"};
        static constexpr std::array<std::string_view, 2> kFalling = {"true", "false"};
        for (const StateFilter::Each& e : f.state.each) {
            const bool flows = is != 0 && (is & 1) != 0;
            if (e.name == "falling" && is != 0) {
                if (!matches_value(e, kFalling, falling ? "true" : "false")) return false;
            } else if (e.name == "level" && flows) {
                if (!matches_value(e, kLevels, kLevels[static_cast<usize>(std::clamp(amount, 1, 8) - 1)])) return false;
            } else {
                return false;
            }
        }
    }
    return sees_sky < 0 || (sees_sky != 0) == level.sees_sky(pos);
}

// ---------------------------------------------------------------------------- entities

namespace {

using E = EntityFilter;

constexpr struct {
    std::string_view name;
    E::Kind kind;
    i8 order;  // PREDICATE_TYPE_ORDER
} kParts[] = {
    {"entity_type", E::kType, -1},
    {"location", E::kLocation, 0},
    {"stepping_on", E::kSteppingOn, 0},
    {"movement_affected_by", E::kMovementAffectedBy, 0},
    {"distance", E::kDistance, 0},
    {"movement", E::kMovement, 0},
    {"effects", E::kEffects, 0},
    {"nbt", E::kNbt, 2},
    {"flags", E::kFlags, 0},
    {"equipment", E::kEquipment, 0},
    {"periodic_tick", E::kPeriodicTick, 0},
    {"vehicle", E::kVehicle, 1},
    {"passenger", E::kPassenger, 1},
    {"targeted_entity", E::kTargetedEntity, 1},
    {"team", E::kTeam, 0},
    {"slots", E::kSlots, 0},
    {"components", E::kComponents, 0},
    {"predicates", E::kPredicates, 0},
    {"entity_tags", E::kEntityTags, 0},
    {"type_specific/lightning", E::kLightning, 1},
    {"type_specific/fishing_hook", E::kFishingHook, 0},
    {"type_specific/player", E::kPlayer, 1},
    {"type_specific/cube_mob", E::kCubeMob, 0},
    {"type_specific/raider", E::kRaider, 0},
    {"type_specific/sheep", E::kSheep, 0},
};
constexpr std::string_view kFlagNames[] = {"is_on_ground", "is_on_fire", "is_sneaking", "is_sprinting",  "is_swimming",
                                           "is_flying",    "is_baby",    "is_in_water", "is_fall_flying"};
constexpr std::string_view kInputs[] = {"forward", "backward", "left", "right", "jump", "sneak", "sprint"};
constexpr std::string_view kModes[] = {"survival", "creative", "adventure", "spectator"};  // GameType, by id
constexpr std::pair<std::string_view, u8> kWorn[] = {
    {"head", equip::kHead}, {"chest", equip::kChest},       {"legs", equip::kLegs},      {"feet", equip::kFeet},
    {"body", equip::kBody}, {"mainhand", equip::kMainhand}, {"offhand", equip::kOffhand}};
// The registry the statistics of a StatType are of, by its id (minecraft:custom_stat's names are the generated ones).
constexpr std::string_view kStatsOf[stat::gen::kTypeCount] = {"minecraft:block",       "minecraft:item",        "minecraft:item",
                                                              "minecraft:item",        "minecraft:item",        "minecraft:item",
                                                              "minecraft:entity_type", "minecraft:entity_type", ""};

bool read_player(LootReading& r, nbt::Tag tag, E::Part& out) {
    if (!read_bounds(r, tag, "level", true, out.number[0])) return false;
    if (const nbt::Tag food = tag.get("food")) {
        if (food.type != nbt::kCompound) return r.no("Not a predicate of food");
        if (!read_bounds(r, food, "level", true, out.number[1]) || !read_bounds(r, food, "saturation", false, out.number[2]))
            return false;
    }
    if (const nbt::Tag modes = tag.get("gamemode")) {
        if (!modes.collection()) return r.no("Not a list of game modes");
        out.any_mode = false;
        for (const nbt::Tag m : modes.elements()) {
            const i32 mode = m.type == nbt::kString ? index_of(kModes, m.str()) : -1;
            if (mode < 0) return r.no("Unknown game mode");
            out.modes = static_cast<u8>(out.modes | 1u << mode);
        }
    }
    if (const nbt::Tag stats = tag.get("stats")) {
        if (!stats.collection()) return r.no("Not a list of statistics");
        for (const nbt::Tag s : stats.elements()) {
            if (s.type != nbt::kCompound) return r.no("Not a statistic");
            E::PlayerStat& stat = out.stats.emplace_back();
            const std::string name = loot_name(s.get("type"));
            const i32 type = index_of(stat::gen::kTypeNames, plain_loot_name(name));
            if (type < 0) return r.no("Unknown type of statistic '" + name + "'");
            if (!s.get("stat")) return r.missing("stat");
            const std::string of = loot_name(s.get("stat"));
            const std::string_view registry = kStatsOf[type];
            const i32 id =
                registry.empty() ? index_of(stat::gen::kCustomNames, plain_loot_name(of)) : registry_entry(registry, of);
            if (id < 0) return r.no("Unknown statistic '" + of + "' of " + name);
            stat.id = stat::of(static_cast<stat::gen::Type>(type), static_cast<u32>(id));
            if (!read_bounds(r, s, "value", true, stat.value)) return false;
        }
    }
    const auto flags = [&](nbt::Tag map, std::vector<std::pair<std::string, bool>>& to, bool names) {
        if (map.type != nbt::kCompound) return r.no("Not a map of booleans");
        const nbt::ByName kept(map);
        for (const nbt::Tag t : map.entries()) {
            if (!kept.kept(t)) continue;
            std::string name = nbt::to_utf8(t.name());
            if (names && name.find(':') == std::string::npos) name.insert(0, "minecraft:");
            if (!t.numeric()) return r.no("Not a boolean: " + name);
            to.emplace_back(std::move(name), t.as_bool());
        }
        return true;
    };
    if (const nbt::Tag recipes = tag.get("recipes"))
        if (!flags(recipes, out.recipes, true)) return false;
    if (const nbt::Tag advancements = tag.get("advancements")) {
        if (advancements.type != nbt::kCompound) return r.no("Not a map of advancements");
        const nbt::ByName kept(advancements);
        for (const nbt::Tag t : advancements.entries()) {
            if (!kept.kept(t)) continue;
            E::PlayerAdvancement& a = out.advancements.emplace_back();
            a.id = nbt::to_utf8(t.name());
            if (a.id.find(':') == std::string::npos) a.id.insert(0, "minecraft:");
            a.by_criteria = !t.numeric();
            if (t.numeric())
                a.done = t.as_bool();
            else if (!flags(t, a.criteria, false))
                return false;
        }
    }
    if (const nbt::Tag looks = tag.get("looking_at"))
        if (!read_entity_filter(r, looks, out.other.emplace_back())) return false;
    if (const nbt::Tag input = tag.get("input")) {
        if (input.type != nbt::kCompound) return r.no("Not a predicate of input");
        out.has_input = true;
        for (usize i = 0; i < std::size(kInputs); ++i)
            if (!read_flag(r, input, kInputs[i], out.flag[i])) return false;
    }
    return true;
}

bool read_part(LootReading& r, nbt::Tag tag, E::Part& out) {
    // ---- those that are no compound
    switch (out.kind) {
        case E::kType: return read_entries(r, tag, "minecraft:entity_type", proto::Tags::Use::kAsked, out.types);
        case E::kNbt: return read_compound(r, tag, out.tag);
        case E::kPeriodicTick:
            out.period = tag.numeric() ? tag.as_int() : 0;
            return out.period > 0 || r.no("Value must be positive: periodic_tick");
        case E::kTeam:
            if (tag.type != nbt::kString) return r.no("Not a string: team");
            out.team = nbt::to_utf8(tag.str());
            return true;
        case E::kEffects: return read_effects_filter(r, tag, out.effects);
        case E::kLocation:
        case E::kSteppingOn:
        case E::kMovementAffectedBy: return read_location_filter(r, tag, out.location.emplace_back());
        case E::kVehicle:
        case E::kPassenger:
        case E::kTargetedEntity: return read_entity_filter(r, tag, out.other.emplace_back());
        default: break;
    }
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of an entity");
    switch (out.kind) {
        case E::kDistance: return read_distance_filter(r, tag, out.distance);
        case E::kMovement: {
            static constexpr std::string_view kFields[] = {
                "x", "y", "z", "speed", "horizontal_speed", "vertical_speed", "fall_distance"};
            for (usize i = 0; i < std::size(kFields); ++i)
                if (!read_bounds(r, tag, kFields[i], false, out.number[i])) return false;
            return true;
        }
        case E::kFlags:
            for (usize i = 0; i < std::size(kFlagNames); ++i)
                if (!read_flag(r, tag, kFlagNames[i], out.flag[i])) return false;
            return true;
        case E::kEquipment:
            for (const auto& [key, slot] : kWorn) {
                const nbt::Tag of = tag.get(key);
                if (!of) continue;
                out.equipment.emplace_back(slot, ItemFilter{});
                if (!read_item_filter(r, of, out.equipment.back().second)) return false;
            }
            return true;
        case E::kSlots: {
            const nbt::ByName kept(tag);
            for (const nbt::Tag t : tag.entries()) {
                if (!kept.kept(t)) continue;
                const std::string name = nbt::to_utf8(t.name());
                const item::SlotRange* const range = item::slot_range(name);
                if (!range) return r.no("Unknown slots '" + name + "'");
                out.slots.emplace_back(range->slots, ItemFilter{});
                if (!read_item_filter(r, t, out.slots.back().second)) return false;
            }
            return true;
        }
        case E::kComponents: return read_exact_components(r, tag, out.components);
        case E::kPredicates: return read_partial_components(r, tag, out.components);
        case E::kEntityTags: {
            static constexpr std::string_view kSets[] = {"any_of", "all_of", "none_of"};
            for (usize i = 0; i < 3; ++i) {
                const nbt::Tag set = tag.get(kSets[i]);
                if (!set) continue;
                if (!set.collection()) return r.no("Not a list of strings: " + std::string(kSets[i]));
                out.has_tags[i] = true;
                for (const nbt::Tag t : set.elements()) {
                    if (t.type != nbt::kString) return r.no("Not a list of strings: " + std::string(kSets[i]));
                    out.tags[i].push_back(nbt::to_utf8(t.str()));
                }
            }
            return true;
        }
        case E::kLightning: {
            const nbt::Tag struck = tag.get("entity_struck");
            return read_bounds(r, tag, "blocks_set_on_fire", true, out.number[0]) &&
                   (!struck || read_entity_filter(r, struck, out.other.emplace_back()));
        }
        case E::kFishingHook: return read_flag(r, tag, "in_open_water", out.flag[0]);
        case E::kPlayer: return read_player(r, tag, out);
        case E::kCubeMob: return read_bounds(r, tag, "size", true, out.number[0]);
        case E::kRaider: {
            bool raid, captain;
            if (!read_flag(r, tag, "has_raid", false, raid) || !read_flag(r, tag, "is_captain", false, captain)) return false;
            out.flag[0] = static_cast<i8>((raid ? 1 : 0) | (captain ? 2 : 0));
            return true;
        }
        case E::kSheep: return read_flag(r, tag, "sheared", out.flag[0]);
        default: return false;
    }
}

bool flags_match(const E::Part& p, const LootLevel::Flags& f) {
    // "isFlying": it glides, or is a player that flies. Of the last two what does not live is as it is asked.
    const bool is[] = {f.on_ground, f.on_fire,  f.sneaking,   f.sprinting, f.swimming, f.living && (f.fall_flying || f.flying),
                       f.baby,      f.in_water, f.fall_flying};
    for (usize i = 0; i < std::size(is); ++i) {
        if (p.flag[i] < 0 || ((i == 6 || i == 8) && !f.living)) continue;
        if (is[i] != (p.flag[i] != 0)) return false;
    }
    return true;
}

bool player_matches(const E::Part& p, LootLevel& level, u32 who) {
    LootLevel::PlayerFacts f;
    if (!level.player(who, f)) return false;
    usize asked = p.stats.size() + 2 * p.recipes.size();
    for (const E::PlayerAdvancement& a : p.advancements) asked += 2 + 2 * a.criteria.size();
    if (!level.work->pay(static_cast<i64>(asked))) return false;
    if (!p.number[0].matches(f.level) || !p.number[1].matches(f.food) ||
        !p.number[2].matches(static_cast<double>(f.saturation)) || (!p.any_mode && !(p.modes >> f.mode & 1)))
        return false;
    for (const E::PlayerStat& s : p.stats)
        if (!s.value.matches(level.stat(who, s.id))) return false;
    for (const auto& [recipe, known] : p.recipes)
        if (level.knows_recipe(who, recipe) != known) return false;
    for (const E::PlayerAdvancement& a : p.advancements) {
        if (!a.by_criteria) {
            if (level.advancement(who, a.id, nullptr) != static_cast<i32>(a.done)) return false;
            continue;
        }
        if (level.advancement(who, a.id, nullptr) < 0) return false;
        for (const auto& [criterion, met] : a.criteria)
            if (level.advancement(who, a.id, &criterion) != static_cast<i32>(met)) return false;
    }
    if (!p.other.empty()) {  // "lookingAt.get().matches(player, entity)": from where the player is
        const u32 seen = level.looked_at(who);
        double at[3];
        level.place(who, at);
        if (seen == LootLevel::kNobody || !p.other[0].matches(level, at, seen)) return false;
    }
    if (p.has_input)
        for (usize i = 0; i < std::size(kInputs); ++i)
            if (p.flag[i] >= 0 && f.input[i] != (p.flag[i] != 0)) return false;
    return true;
}

bool part_matches(const E::Part& p, LootLevel& level, const double* from, u32 who) {
    if (!level.work->pay()) return false;
    double at[3];
    const auto middle = [&](BlockPos pos) {  // Vec3.atCenterOf
        return p.location[0].matches(level, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5);
    };
    const auto other = [&](u32 of) { return p.other[0].matches(level, from, of); };
    switch (p.kind) {
        case E::kType: return in_set(p.types, level.type(who));
        case E::kLocation: return level.place(who, at), p.location[0].matches(level, at[0], at[1], at[2]);
        case E::kSteppingOn: return level.flags(who).on_ground && middle(level.on_pos(who));
        case E::kMovementAffectedBy: return middle(level.slowed_at(who));
        case E::kDistance: {
            if (!from) return false;
            const double of[3] = {from[0], from[1], from[2]};
            level.place(who, at);
            return p.distance.matches(of, at);
        }
        case E::kMovement: {
            double v[3], fall;
            level.movement(who, v, fall);
            for (double& a : v) a *= 20.0;
            return p.number[0].matches(v[0]) && p.number[1].matches(v[1]) && p.number[2].matches(v[2]) &&
                   p.number[3].matches_sqr(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) &&
                   p.number[4].matches_sqr(v[0] * v[0] + v[2] * v[2]) && p.number[5].matches(std::fabs(v[1])) &&
                   p.number[6].matches(fall);
        }
        case E::kEffects: {
            if (!level.flags(who).living) return false;
            std::vector<EffectFacts> has;
            level.effects(who, has);
            if (!level.work->pay(static_cast<i64>(has.size() + p.effects.each.size()))) return false;
            return std::all_of(p.effects.each.begin(), p.effects.each.end(), [&](const EffectsFilter::Each& e) {
                const auto its = std::find_if(has.begin(), has.end(), [&](const EffectFacts& f) { return f.id == e.effect; });
                return its != has.end() && e.matches(*its);
            });
        }
        case E::kNbt: return tag_matches(level, p.tag, level.saved(who));
        case E::kFlags: return flags_match(p, level.flags(who));
        case E::kEquipment:
            return level.flags(who).living && std::all_of(p.equipment.begin(), p.equipment.end(), [&](const auto& e) {
                       return e.second.test(level.worn(who, e.first), level.work);
                   });
        case E::kPeriodicTick: return level.ticks(who) % p.period == 0;
        case E::kVehicle: return other(level.vehicle(who));
        case E::kPassenger: {
            std::vector<u32> all;
            level.passengers(who, all);
            return std::any_of(all.begin(), all.end(), other);
        }
        case E::kTargetedEntity: return other(level.target(who));
        case E::kTeam: {
            const std::string its = level.team(who);
            return !its.empty() && its == p.team;
        }
        case E::kSlots: {
            const std::unique_ptr<SlotHolder> has = level.slots(who);
            return std::all_of(p.slots.begin(), p.slots.end(), [&](const auto& s) {
                return has && std::any_of(s.first.begin(), s.first.end(),
                                          [&](i32 n) { return has->has(n) && s.second.test(has->get(n), level.work); });
            });
        }
        case E::kComponents:
        case E::kPredicates: return p.components.test(EntityComponents(level, who), level.work);
        case E::kEntityTags: {
            const std::vector<std::string>* const has = level.tags(who);
            const usize sought = p.tags[0].size() + p.tags[1].size() + p.tags[2].size();
            if (!level.work->pay(static_cast<i64>(sought * (1 + (has ? has->size() / 4 : 0))))) return false;
            const auto there = [&](const std::string& t) { return has && std::find(has->begin(), has->end(), t) != has->end(); };
            return (!p.has_tags[0] || std::any_of(p.tags[0].begin(), p.tags[0].end(), there)) &&
                   (!p.has_tags[2] || std::none_of(p.tags[2].begin(), p.tags[2].end(), there)) &&
                   (!p.has_tags[1] || std::all_of(p.tags[1].begin(), p.tags[1].end(), there));
        }
        case E::kLightning: {
            const i32 fires = level.fires(who);
            if (fires < 0 || !p.number[0].matches(fires)) return false;
            if (p.other.empty()) return true;
            std::vector<u32> hit;
            level.struck(who, hit);
            return std::any_of(hit.begin(), hit.end(), other);
        }
        case E::kFishingHook: return p.flag[0] < 0 || level.open_water(who) == p.flag[0];
        case E::kPlayer: return player_matches(p, level, who);
        case E::kCubeMob: {
            const i32 size = level.cube_size(who);
            return size >= 0 && p.number[0].matches(size);
        }
        case E::kRaider: return level.raider(who) == p.flag[0];
        case E::kSheep: {
            const i32 sheared = level.sheared(who);
            return sheared >= 0 && (p.flag[0] < 0 || sheared == p.flag[0]);
        }
    }
    return false;
}

}  // namespace

bool read_distance_filter(LootReading& r, nbt::Tag tag, DistanceFilter& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of a distance");
    return read_bounds(r, tag, "x", false, out.x) && read_bounds(r, tag, "y", false, out.y) &&
           read_bounds(r, tag, "z", false, out.z) && read_bounds(r, tag, "horizontal", false, out.horizontal) &&
           read_bounds(r, tag, "absolute", false, out.absolute);
}

bool DistanceFilter::matches(const double (&from)[3], const double (&to)[3]) const {
    // (In floats: "(float) (x0 - x1)", and what is asked in doubles is their absolute values and the sums of their squares.)
    const float dx = static_cast<float>(from[0] - to[0]), dy = static_cast<float>(from[1] - to[1]),
                dz = static_cast<float>(from[2] - to[2]);
    return x.matches(static_cast<double>(std::fabs(dx))) && y.matches(static_cast<double>(std::fabs(dy))) &&
           z.matches(static_cast<double>(std::fabs(dz))) && horizontal.matches_sqr(static_cast<double>(dx * dx + dz * dz)) &&
           absolute.matches_sqr(static_cast<double>(dx * dx + dy * dy + dz * dz));
}

bool read_entity_filter(LootReading& r, nbt::Tag tag, EntityFilter& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of an entity");
    const nbt::ByName kept(tag);
    std::vector<std::pair<i8, EntityFilter::Part>> parts;
    for (const nbt::Tag t : tag.entries()) {
        if (!kept.kept(t)) continue;
        const std::string key = nbt::to_utf8(t.name());
        const std::string_view plain = key.find(':') == std::string::npos ? std::string_view(key) : plain_loot_name(key);
        const auto* const at = std::find_if(std::begin(kParts), std::end(kParts), [&](const auto& k) { return k.name == plain; });
        if (at == std::end(kParts)) return r.no("Unknown predicate of an entity '" + key + "'");
        auto& [order, part] = parts.emplace_back();
        order = at->order, part.kind = at->kind;
        if (!read_part(r, t, part)) return false;
    }
    std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [order, part] : parts) out.parts.push_back(std::move(part));
    return true;
}

bool EntityFilter::matches(LootLevel& level, const double* from, u32 who) const {
    if (who == LootLevel::kNobody) return false;
    return std::all_of(parts.begin(), parts.end(), [&](const Part& p) { return part_matches(p, level, from, who); });
}

bool read_damage_filter(LootReading& r, nbt::Tag tag, DamageFilter& out) {
    if (tag.type != nbt::kCompound) return r.no("Not a predicate of damage");
    if (const nbt::Tag tags = tag.get("tags")) {
        if (!tags.collection()) return r.no("Not a list of tags");
        for (const nbt::Tag t : tags.elements()) {
            const nbt::Tag id = t.type == nbt::kCompound ? t.get("id") : nbt::Tag{};
            const nbt::Tag expected = t.type == nbt::kCompound ? t.get("expected") : nbt::Tag{};
            if (!id || !expected.numeric()) return r.missing(id ? "expected" : "id");
            DamageFilter::Tagged& of = out.tags.emplace_back();
            of.expected = expected.as_bool();
            if (!read_entries(r, id, "minecraft:damage_type", proto::Tags::Use::kAsked, of.types)) return false;
        }
    }
    if (const nbt::Tag direct = tag.get("direct_entity"))
        if (!read_entity_filter(r, direct, out.direct.emplace_back())) return false;
    if (const nbt::Tag source = tag.get("source_entity"))
        if (!read_entity_filter(r, source, out.source.emplace_back())) return false;
    return read_flag(r, tag, "is_direct", out.is_direct);
}

}  // namespace server
