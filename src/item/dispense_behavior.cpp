// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/dispense_behavior.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"

namespace item {

namespace reg = proto::reg;
namespace component = proto::gen::component;

namespace {

constexpr std::string_view kTypes[] = {"minecraft:brush_armadillo",
                                       "minecraft:charge_respawn_anchor",
                                       "minecraft:convert_to_mud",
                                       "minecraft:drop_item",
                                       "minecraft:empty_bucket",
                                       "minecraft:equip",
                                       "minecraft:equip_chest",
                                       "minecraft:equip_sulfur_cube",
                                       "minecraft:fill_bottle",
                                       "minecraft:fill_bucket",
                                       "minecraft:grow_plant",
                                       "minecraft:ignite",
                                       "minecraft:insert_into_container",
                                       "minecraft:place_armor_stand",
                                       "minecraft:place_boat",
                                       "minecraft:place_minecart",
                                       "minecraft:place_block",
                                       "minecraft:shear",
                                       "minecraft:shoot_projectile",
                                       "minecraft:spawn_golem_from_carved_pumpkin",
                                       "minecraft:spawn_mob",
                                       "minecraft:spawn_tnt",
                                       "minecraft:spawn_wither_from_wither_skeleton_skull",
                                       "minecraft:transform_block"};
static_assert(std::size(kTypes) == kDispenseTypes && static_cast<u32>(Dispense::kTransformBlock) + 1 == kDispenseTypes);
constexpr std::string_view kDrawn[] = {"minecraft:constant", "minecraft:uniform", "minecraft:clamped_normal",
                                       "minecraft:trapezoid"};  // FloatProviders.bootstrap
// The fields of each, in the order of its codec.
constexpr std::string_view kDrawnFields[][4] = {
    {"value"}, {"min_inclusive", "max_exclusive"}, {"mean", "deviation", "min", "max"}, {"min", "max", "plateau"}};
constexpr u32 kDrawnCount[] = {1, 2, 4, 3};

// Identifier.CODEC, in full; "": it is no identifier.
std::string identifier(nbt::Tag tag) {
    if (tag.type != nbt::kString) return {};
    const std::string said = nbt::to_utf8(tag.str());
    proto::Identifier id;
    if (!proto::parse_identifier(said, id)) return {};
    return std::string(id.ns).append(":").append(id.path);
}

struct Reading {
    std::string& why;
    bool partial = false;  // (codec.hpp: value_from_nbt)
    bool no(std::string what) {
        why = std::move(what);
        return false;
    }
    // A registry's entry by name (byNameCodec), of `names`.
    template <usize N>
    bool named(nbt::Tag in, std::string_view key, const std::string_view (&names)[N], std::string_view registry, u32& out) {
        const nbt::Tag field = in.get(key);
        if (!field) return no("No key " + std::string(key));
        const std::string id = identifier(field);
        if (id.empty()) return no("Not a valid resource location: " + std::string(key));
        const auto* const at = std::find(std::begin(names), std::end(names), id);
        if (at == std::end(names)) return no("Unknown registry key in " + std::string(registry) + ": " + id);
        out = static_cast<u32>(at - std::begin(names));
        return true;
    }
    // Codec.FLOAT.fieldOf(key)
    bool number(nbt::Tag in, std::string_view key, float& out) {
        const nbt::Tag field = in.get(key);
        if (!field.numeric()) return no(field ? "Not a number: " + std::string(key) : "No key " + std::string(key));
        out = field.as_float();
        return true;
    }
    // ExtraCodecs.floatRange(0, most).fieldOf(key): by Float.compareTo, for which a NaN is above all. (And -0.0 is under 0.0: but
    // no tag has one, FloatTag.valueOf makes 0.0 of it - whether typed, or in a client's bytes. The writer does so here.)
    bool within(nbt::Tag in, std::string_view key, float most, float& out) {
        if (!number(in, key, out)) return false;
        if (out >= 0.0f && out <= most) return true;
        return no("Value must be within range [0.0;" + std::to_string(static_cast<i32>(most)) + ".0]: " + std::string(key));
    }
    // FloatProviders.CODEC.fieldOf(key): a number, or {type, ...}
    bool drawn(nbt::Tag in, std::string_view key, DrawnFloat& out) {
        const nbt::Tag field = in.get(key);
        if (field.numeric()) return out.kind = DrawnFloat::kConstant, out.v[0] = field.as_float(), true;
        if (field.type != nbt::kCompound) return no(field ? "Not a map: " + std::string(key) : "No key " + std::string(key));
        u32 kind;
        if (!named(field, "type", kDrawn, "minecraft:float_provider_type", kind)) return false;
        out.kind = static_cast<DrawnFloat::Kind>(kind);
        for (u32 i = 0; i < kDrawnCount[kind]; ++i)
            if (!number(field, kDrawnFields[kind][i], out.v[i])) return false;
        const float (&v)[4] = out.v;
        switch (out.kind) {
            case DrawnFloat::kConstant: return true;
            case DrawnFloat::kUniform: return !(v[1] <= v[0]) || no("Max must be larger than min");  // (NaN is let by)
            case DrawnFloat::kClampedNormal: return !(v[3] < v[2]) || no("Max must be larger than min");
            case DrawnFloat::kTrapezoid:
                if (v[1] < v[0]) return no("Max must be larger than min");
                return !(v[2] > v[1] - v[0]) || no("Plateau can at most be the full span");
        }
        return true;
    }
    bool projectile(nbt::Tag in, DispenseBehavior& out) {
        const nbt::Tag offset = in.get("offset");  // Vec3.CODEC: a list of three doubles
        if (!offset.collection()) return no("Input is not a list of 3 elements: offset");
        u32 n = 0;
        for (const nbt::Tag e : offset.elements()) {
            if (!e.numeric()) {
                if (partial) continue;
                return no("Not a number: offset");
            }
            if (n < 3) out.offset[n] = e.as_double();
            ++n;
        }
        if (n < 3 || (n > 3 && !partial)) return no("Input is not a list of 3 elements: offset");  // (Util.fixedSize)
        const nbt::Tag scale = in.get("scale");
        if (!scale.numeric()) return no("No key scale");
        out.scale = scale.as_double();
        if (!within(in, "uncertainty", 128.0f, out.uncertainty) || !within(in, "power", 128.0f, out.power)) return false;
        const nbt::Tag heard = in.get("sound");  // (a field it may do without)
        if (!heard || this->heard(heard, out)) return true;
        out.heard.clear();
        return partial;
    }
    bool heard(nbt::Tag heard, DispenseBehavior& out) {
        base::ByteBuf sound;  // (a sound is read and written as the component that is nothing else)
        if (heard.type != nbt::kCompound || value_from_nbt(component::kBreakSound, heard.get("sound"), sound) != Verdict::kOk)
            return no("No such sound: sound");
        out.heard.assign(sound.data, sound.data + sound.len);
        return drawn(heard, "volume", out.volume) && drawn(heard, "pitch", out.pitch);
    }
    bool one(nbt::Tag in, DispenseBehavior& out) {
        if (in.type != nbt::kCompound) return no("Not a map");
        u32 type;
        if (!named(in, "type", kTypes, "minecraft:dispense_behavior_type", type)) return false;
        out.type = static_cast<Dispense>(type);
        if (out.type == Dispense::kShootProjectile) return projectile(in, out);
        if (out.type != Dispense::kTransformBlock) return true;
        const std::string transformer = identifier(in.get("transformer"));
        out.transformer =
            transformer.empty() ? reg::kGone : reg::find_carried(reg::registries[reg::block_transformer::kRegistry], transformer);
        if (out.transformer != reg::kGone) return true;
        return no("Failed to get element " + transformer + " from registry minecraft:block_transformer");
    }
};

void put_drawn(nbt::Writer& w, std::string_view name, const DrawnFloat& f) {
    if (f.kind == DrawnFloat::kConstant) return w.put_float(name, f.v[0]);
    w.begin_compound(name);
    for (u32 i = 0; i < kDrawnCount[f.kind]; ++i) w.put_float(kDrawnFields[f.kind][i], f.v[i]);
    w.put_string("type", kDrawn[f.kind]);
    w.end_compound();
}

// The number of the entry that a value names, a tag in the wire form.
u32 entry_named(std::span<const u8> value) {
    nbt::Doc doc;
    if (doc.parse(value, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return reg::kGone;
    return reg::find_carried(reg::registries[reg::dispense_behavior::kRegistry], identifier(doc.root()));
}

}  // namespace

std::string_view dispense_type_name(Dispense type) { return kTypes[static_cast<u32>(type)]; }

bool read_dispense_behaviors(nbt::Tag tag, std::vector<DispenseBehavior>& out, std::string& why, bool partial) {
    out.clear();
    if (!tag.collection()) return why = "Not a list", false;
    out.reserve(tag.size());
    Reading r{why, partial};
    for (const nbt::Tag e : tag.elements()) {
        if (r.one(e, out.emplace_back())) continue;
        if (!partial) return false;
        out.pop_back();
    }
    return true;
}

void write_dispense_behaviors(std::span<const DispenseBehavior> all, nbt::Writer& w) {
    for (const DispenseBehavior& b : all) {
        if (b.type == Dispense::kShootProjectile) {
            w.begin_list("offset", nbt::kDouble, 3);
            for (const double v : b.offset) w.put_double(v);
            w.put_double("scale", b.scale);
            w.put_float("uncertainty", b.uncertainty);
            w.put_float("power", b.power);
            if (b.has_sound()) {
                w.begin_compound("sound");
                value_to_nbt(component::kBreakSound, b.heard, w, "sound");
                put_drawn(w, "volume", b.volume);
                put_drawn(w, "pitch", b.pitch);
                w.end_compound();
            }
        } else if (b.type == Dispense::kTransformBlock) {
            w.put_string("transformer", reg::registries[reg::block_transformer::kRegistry].names[b.transformer]);
        }
        w.put_string("type", dispense_type_name(b.type));  // (behind the fields: KeyDispatchCodec.encode)
        w.end_compound();
    }
}

bool DispensedBy::behaviors(std::vector<DispenseBehavior>& out) const {
    out.clear();
    nbt::Doc doc;
    std::string why;
    return state == kList && doc.parse(list, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           read_dispense_behaviors(doc.root(), out, why);
}

DispensedBy dispense_behavior_of(const ItemStack& stack) {
    DispensedBy by;
    if (stack.empty()) return by;
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kDispenseBehavior);
        if (f.state == Patches::State::kRemoved) return by;
        if (f.state == Patches::State::kSet) {
            if (f.value[0] != nbt::kString) return by.state = DispensedBy::kList, by.list = f.value, by;
            by.entry = entry_named(f.value);
            by.state = by.entry == reg::kGone ? DispensedBy::kNone : DispensedBy::kEntry;
            return by;
        }
    }
    // What the items name is the jar's to say, and an entry of the jar's keeps its number whatever the packs: worked out once.
    static const std::vector<u16> of_items = [] {
        std::vector<u16> entries(world::item_count(), 0xFFFF);
        for (u32 item = 1; item < entries.size(); ++item)
            if (const Default d = default_of(item, component::kDispenseBehavior); d.read)
                entries[item] = static_cast<u16>(entry_named(d.value));
        return entries;
    }();
    by.entry = of_items[stack.item()];
    by.state = by.entry == 0xFFFF ? DispensedBy::kNone : DispensedBy::kEntry;
    return by;
}

}  // namespace item
