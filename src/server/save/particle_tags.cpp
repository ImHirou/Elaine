// SPDX-License-Identifier: GPL-3.0-or-later
// Particles with their options. Ports of the codecs of (26.4) ParticleTypes, BlockParticleOption, ColorParticleOption,
// PowerParticleOption, SpellParticleOption, DustParticleOptions, DustColorTransitionOptions, SculkChargeParticleOptions,
// ShriekParticleOption, ItemParticleOption, VibrationParticleOption, TrailParticleOption, GeyserParticleOptions,
// GeyserBaseParticleOptions, WaterCurrentDownParticleOptions and BubbleColumnUpParticleOptions; which type carries which is a
// table (gen_effects.PARTICLE_OPTIONS).
#include "server/save/particle_tags.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>

#include "item/codec.hpp"
#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP

namespace server {

namespace fx = proto::gen::effect;
namespace sreg = proto::gen::static_registry;

namespace {

static_assert(std::size(sreg::kParticleTypeNames) == fx::kParticleTypeCount);

// ByteBufCodecs over what is put: the type, then its options.
struct Wire {
    base::ByteBuf buf;
    void varint(u32 v) { buf.commit(proto::put_varint(buf.reserve(8), v)); }
    void int32(u32 v) { buf.commit(proto::put_be32(buf.reserve(4), v)); }
    void float32(float v) { buf.commit(proto::put_f32(buf.reserve(4), v)); }
};

// ARGB.as8BitChannel: "Mth.floor(value * 255.0f)", of which a colour takes the low eight bits.
u32 channel(double v) { return static_cast<u32>(proto::floor_int(static_cast<double>(static_cast<float>(v) * 255.0f))) & 0xFF; }

// ExtraCodecs.RGB_COLOR_CODEC and ARGB_COLOR_CODEC: an int, or three floats - opaque - or four, of which the last is how
// opaque ("ARGB.colorFromFloat(v.w(), v.x(), v.y(), v.z())").
bool colour_of(nbt::Tag t, bool with_alpha, u32& out) {
    if (t.numeric()) {
        out = static_cast<u32>(t.as_int());
        return true;
    }
    double v[4] = {0, 0, 0, 1};
    if (!t.collection() || t.size() != (with_alpha ? 4u : 3u) || !doubles_of(t, {v, with_alpha ? usize{4} : usize{3}}))
        return false;
    out = channel(v[3]) << 24 | channel(v[0]) << 16 | channel(v[1]) << 8 | channel(v[2]);
    return true;
}
// ExtraCodecs.POSITIVE_INT is all that vanilla asks of `water_blocks` - and a client that is shown a geyser makes that many
// plumes and two with every tick of its (GeyserEruptionParticle.tick), each of which is as high. A geyser of the world has four
// at the most (PotentSulfurBlock.ALLOWED_WATER_BLOCKS_ABOVE).
constexpr i32 kMostWater = 64;

// ScalableParticleOptionsBase.SCALE: from 0.01 to 4.
bool scale_of(nbt::Tag t, float& out) {
    if (!t.numeric()) return false;
    out = t.as_float();
    return out >= 0.01f && out <= 4.0f;
}

// ExtraCodecs.floatRange(0, most), which compares by Float.compareTo: -0.0 is less than 0, and a NaN more than anything.
bool within(nbt::Tag t, float most, float& out) {
    if (!t.numeric()) return false;
    out = t.as_float();
    return !std::signbit(out) && out <= most;
}

void finish(Wire& wire, base::ByteBuf& tag, Particle& out) {
    out.wire.assign(wire.buf.data, wire.buf.data + wire.buf.len);
    out.tag.assign(tag.data, tag.data + tag.len);
}

}  // namespace

item::Verdict read_particle_options(u32 type, nbt::Tag tag, Particle& out, std::string& why, bool partial) {
    out = {};
    const auto no = [&](std::string_view name) {  // a field that is not there, or is not what it is to be
        why = "'" + std::string(name) + "' is not there, or not what it has to be";
        return item::Verdict::kMalformed;
    };
    const auto of = [&](std::string_view name) { return tag.type == nbt::kCompound ? tag.get(name) : nbt::Tag{}; };
    // ExtraCodecs.POSITIVE_INT
    const auto positive = [&](std::string_view name, i32& v) {
        const nbt::Tag t = of(name);
        v = t.numeric() ? t.as_int() : 0;
        return v > 0;
    };
    Wire wire;
    wire.varint(type);
    base::ByteBuf text;
    nbt::Writer w(text);
    w.root(nbt::kCompound);
    w.put_string("type", sreg::kParticleTypeNames[type]);
    u32 colour = 0, other = 0;
    float number = 1.0f;
    i32 count = 0;
    switch (fx::kParticleOptions[type]) {
        case fx::kOptionNone: break;
        case fx::kOptionBlock: {  // "withAlternative(BlockState.CODEC, BLOCK.byNameCodec(), Block::defaultBlockState)"
            world::BlockState state;
            if (!block_state_of(of("block_state"), state)) return no("block_state");
            wire.varint(state);
            put_block_state(w, "block_state", state);
            break;
        }
        case fx::kOptionColor:
            if (!colour_of(of("color"), true, colour)) return no("color");
            wire.int32(colour);
            w.put_int("color", static_cast<i32>(colour));
            break;
        case fx::kOptionPower:  // "Codec.FLOAT ... optionalFieldOf("power", create(type, 1.0f))"
            if (const nbt::Tag power = of("power")) {
                if (!power.numeric()) return no("power");
                number = power.as_float();
                w.put_float("power", number);  // (written wherever it was said: a PowerParticleOption has no equals)
            }
            wire.float32(number);
            break;
        case fx::kOptionSpell: {
            colour = 0xFFFFFFFFu;  // "optionalFieldOf("color", -1)", "optionalFieldOf("power", 1.0f)"
            if (const nbt::Tag c = of("color"); c && !colour_of(c, false, colour)) return no("color");
            if (const nbt::Tag power = of("power")) {
                if (!power.numeric()) return no("power");
                number = power.as_float();
            }
            wire.int32(colour);
            wire.float32(number);
            if (colour != 0xFFFFFFFFu) w.put_int("color", static_cast<i32>(colour));
            if (number != 1.0f) w.put_float("power", number);
            break;
        }
        case fx::kOptionDust:
            if (!colour_of(of("color"), false, colour)) return no("color");
            if (!scale_of(of("scale"), number)) return no("scale");
            wire.int32(colour);
            wire.float32(number);
            w.put_int("color", static_cast<i32>(colour));
            w.put_float("scale", number);
            break;
        case fx::kOptionDustTransition:
            if (!colour_of(of("from_color"), false, colour)) return no("from_color");
            if (!colour_of(of("to_color"), false, other)) return no("to_color");
            if (!scale_of(of("scale"), number)) return no("scale");
            wire.int32(colour);
            wire.int32(other);
            wire.float32(number);
            w.put_int("from_color", static_cast<i32>(colour));
            w.put_int("to_color", static_cast<i32>(other));
            w.put_float("scale", number);
            break;
        case fx::kOptionRoll:
            if (!of("roll").numeric()) return no("roll");
            wire.float32(of("roll").as_float());
            w.put_float("roll", of("roll").as_float());
            break;
        case fx::kOptionDelay:
            if (!of("delay").numeric()) return no("delay");
            wire.varint(static_cast<u32>(of("delay").as_int()));
            w.put_int("delay", of("delay").as_int());
            break;
        case fx::kOptionItem: {  // ItemStackTemplate.CODEC, whose wire form is its STREAM_CODEC's
            const nbt::Tag stack = of("item");
            base::ByteBuf value;
            const item::Verdict v = stack ? item::template_from_nbt(stack, value, partial) : item::Verdict::kMalformed;
            if (v == item::Verdict::kUnsupported) why = "'item' has components this server does not read";
            if (v != item::Verdict::kOk) return v == item::Verdict::kUnsupported ? v : no("item");
            wire.buf.append(value.data, value.len);
            item::template_to_nbt({value.data, value.len}, w, "item");
            break;
        }
        case fx::kOptionVibration: {
            // "PositionSource.CODEC.validate(e -> e instanceof EntityPositionSource ? error("Entity position sources are not
            // allowed") : success(e))": a block it is, then - BlockPos.CODEC, three ints and no more.
            const nbt::Tag to = of("destination"), ticks = of("arrival_in_ticks");
            const nbt::Tag kind = to.type == nbt::kCompound ? to.get("type") : nbt::Tag{};
            const nbt::Tag pos = to.type == nbt::kCompound ? to.get("pos") : nbt::Tag{};
            i32 at[3];
            if (kind.type != nbt::kString ||
                (kind.str() != "block" && kind.str() != "minecraft:block" && kind.str() != ":block") || !pos.collection() ||
                pos.size() != 3 || !three_ints(pos, at))
                return no("destination");
            if (!ticks.numeric()) return no("arrival_in_ticks");
            wire.varint(0);  // (PositionSourceType.BLOCK)
            wire.buf.commit(proto::put_be64(wire.buf.reserve(8), proto::pack_block_pos(at[0], at[1], at[2])));
            wire.varint(static_cast<u32>(ticks.as_int()));
            w.begin_compound("destination");
            w.put_string("type", "minecraft:block");
            w.put_int_array("pos", at);
            w.end_compound();
            w.put_int("arrival_in_ticks", ticks.as_int());
            break;
        }
        case fx::kOptionTrail: {
            const nbt::Tag to = of("target");  // Vec3.CODEC: three doubles and no more
            double at[3];
            if (!to.collection() || to.size() != 3 || !doubles_of(to, at)) return no("target");
            if (!colour_of(of("color"), false, colour)) return no("color");
            if (!positive("duration", count)) return no("duration");
            for (const double v : at) wire.buf.commit(proto::put_f64(wire.buf.reserve(8), v));
            wire.int32(colour);
            wire.varint(static_cast<u32>(count));
            w.begin_list("target", nbt::kDouble, 3);
            for (const double v : at) w.put_double(v);
            w.put_int("color", static_cast<i32>(colour));
            w.put_int("duration", count);
            break;
        }
        case fx::kOptionGeyser:
        case fx::kOptionGeyserBase:
            if (!positive("water_blocks", count)) return no("water_blocks");
            if (count > kMostWater) {
                why = "'water_blocks' is more than this server lets a client make particles of";
                return item::Verdict::kUnsupported;
            }
            wire.int32(static_cast<u32>(count));
            w.put_int("water_blocks", count);
            if (fx::kParticleOptions[type] == fx::kOptionGeyser) break;
            if (!of("burst_impulse_base").numeric()) return no("burst_impulse_base");
            wire.float32(of("burst_impulse_base").as_float());
            w.put_float("burst_impulse_base", of("burst_impulse_base").as_float());
            break;
        case fx::kOptionCurrentDown:  // ExtraCodecs.NON_NEGATIVE_FLOAT
            if (!within(of("radius"), std::numeric_limits<float>::max(), number)) return no("radius");
            wire.float32(number);
            w.put_float("radius", number);
            break;
        case fx::kOptionColumnUp:  // "ExtraCodecs.floatRange(0, 1).optionalFieldOf("pop_chance", 0.0f)"
            number = 0.0f;
            if (const nbt::Tag chance = of("pop_chance"); chance && !within(chance, 1.0f, number)) return no("pop_chance");
            wire.float32(number);
            if (number != 0.0f) w.put_float("pop_chance", number);
            break;
    }
    w.end_compound();
    finish(wire, text, out);
    return item::Verdict::kOk;
}

bool read_particle(nbt::Tag tag, Particle& out) {
    out = {};
    if (tag.type != nbt::kCompound) return true;
    const nbt::Tag name = tag.get("type");
    if (name.type != nbt::kString) return true;
    std::string id = nbt::to_utf8(name.str());
    if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    const u32 type = find_particle(id);
    std::string why;
    return type == kNoParticle || read_particle_options(type, tag, out, why, true) != item::Verdict::kUnsupported;
}

u32 find_particle(std::string_view id) {
    const auto* const at = std::find(std::begin(sreg::kParticleTypeNames), std::end(sreg::kParticleTypeNames), id);
    return at == std::end(sreg::kParticleTypeNames) ? kNoParticle : static_cast<u32>(at - std::begin(sreg::kParticleTypeNames));
}
std::span<const std::string_view> particle_names() { return sreg::kParticleTypeNames; }

Particle particle_with(u32 type, u32 argb, float power) {
    Particle out;
    Wire wire;
    wire.varint(type);
    base::ByteBuf text;
    nbt::Writer w(text);
    w.root(nbt::kCompound);
    w.put_string("type", sreg::kParticleTypeNames[type]);
    if (fx::kParticleOptions[type] == fx::kOptionColor) {
        wire.int32(argb);
        w.put_int("color", static_cast<i32>(argb));
    } else if (fx::kParticleOptions[type] == fx::kOptionPower) {
        wire.float32(power);
        w.put_float("power", power);
    } else {
        DCHECK(fx::kParticleOptions[type] == fx::kOptionNone);
    }
    w.end_compound();
    finish(wire, text, out);
    return out;
}

}  // namespace server
