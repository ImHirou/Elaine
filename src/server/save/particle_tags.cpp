// SPDX-License-Identifier: GPL-3.0-or-later
// Particles with their options. Ports of the codecs of (26.3) ParticleTypes, BlockParticleOption, ColorParticleOption,
// PowerParticleOption, SpellParticleOption, DustParticleOptions, DustColorTransitionOptions, SculkChargeParticleOptions and
// ShriekParticleOption; which type carries which is a table (gen_effects.PARTICLE_OPTIONS).
#include "server/save/particle_tags.hpp"

#include <algorithm>
#include <iterator>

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
// ScalableParticleOptionsBase.SCALE: from 0.01 to 4.
bool scale_of(nbt::Tag t, float& out) {
    if (!t.numeric()) return false;
    out = t.as_float();
    return out >= 0.01f && out <= 4.0f;
}

void finish(Wire& wire, base::ByteBuf& tag, Particle& out) {
    out.wire.assign(wire.buf.data, wire.buf.data + wire.buf.len);
    out.tag.assign(tag.data, tag.data + tag.len);
}

}  // namespace

bool read_particle(nbt::Tag tag, Particle& out) {
    out = {};
    if (tag.type != nbt::kCompound) return true;
    const nbt::Tag name = tag.get("type");
    if (name.type != nbt::kString) return true;
    std::string id = nbt::to_utf8(name.str());
    if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    const auto* const at = std::find(std::begin(sreg::kParticleTypeNames), std::end(sreg::kParticleTypeNames), id);
    if (at == std::end(sreg::kParticleTypeNames)) return true;
    const u32 type = static_cast<u32>(at - std::begin(sreg::kParticleTypeNames));
    Wire wire;
    wire.varint(type);
    base::ByteBuf text;
    nbt::Writer w(text);
    w.root(nbt::kCompound);
    w.put_string("type", *at);
    u32 colour = 0, other = 0;
    float number = 1.0f;
    switch (fx::kParticleOptions[type]) {
        case fx::kOptionNone: break;
        case fx::kOptionBlock: {  // "withAlternative(BlockState.CODEC, BLOCK.byNameCodec(), Block::defaultBlockState)"
            world::BlockState state;
            if (!block_state_of(tag.get("block_state"), state)) return true;
            wire.varint(state);
            put_block_state(w, "block_state", state);
            break;
        }
        case fx::kOptionColor:
            if (!colour_of(tag.get("color"), true, colour)) return true;
            wire.int32(colour);
            w.put_int("color", static_cast<i32>(colour));
            break;
        case fx::kOptionPower:  // "Codec.FLOAT ... optionalFieldOf("power", create(type, 1.0f))"
            if (const nbt::Tag power = tag.get("power")) {
                if (!power.numeric()) return true;
                number = power.as_float();
                w.put_float("power", number);  // (written wherever it was said: a PowerParticleOption has no equals)
            }
            wire.float32(number);
            break;
        case fx::kOptionSpell: {
            colour = 0xFFFFFFFFu;  // "optionalFieldOf("color", -1)", "optionalFieldOf("power", 1.0f)"
            if (const nbt::Tag c = tag.get("color"); c && !colour_of(c, false, colour)) return true;
            if (const nbt::Tag power = tag.get("power")) {
                if (!power.numeric()) return true;
                number = power.as_float();
            }
            wire.int32(colour);
            wire.float32(number);
            if (colour != 0xFFFFFFFFu) w.put_int("color", static_cast<i32>(colour));
            if (number != 1.0f) w.put_float("power", number);
            break;
        }
        case fx::kOptionDust:
            if (!colour_of(tag.get("color"), false, colour) || !scale_of(tag.get("scale"), number)) return true;
            wire.int32(colour);
            wire.float32(number);
            w.put_int("color", static_cast<i32>(colour));
            w.put_float("scale", number);
            break;
        case fx::kOptionDustTransition:
            if (!colour_of(tag.get("from_color"), false, colour) || !colour_of(tag.get("to_color"), false, other) ||
                !scale_of(tag.get("scale"), number))
                return true;
            wire.int32(colour);
            wire.int32(other);
            wire.float32(number);
            w.put_int("from_color", static_cast<i32>(colour));
            w.put_int("to_color", static_cast<i32>(other));
            w.put_float("scale", number);
            break;
        case fx::kOptionRoll:
            if (!tag.get("roll").numeric()) return true;
            wire.float32(tag.get("roll").as_float());
            w.put_float("roll", tag.get("roll").as_float());
            break;
        case fx::kOptionDelay:
            if (!tag.get("delay").numeric()) return true;
            wire.varint(static_cast<u32>(tag.get("delay").as_int()));
            w.put_int("delay", tag.get("delay").as_int());
            break;
        default: return false;
    }
    w.end_compound();
    finish(wire, text, out);
    return true;
}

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
