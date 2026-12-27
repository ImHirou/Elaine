// SPDX-License-Identifier: GPL-3.0-or-later
// EnvironmentAttributeMap (net.minecraft.world.attribute, 26.3): what a biome says of the attributes of a place - its fog and its
// music, what spawns there, whether a golem melts -, as it stands in a file, by the codec of each. A dimension type has the same
// field, and a timeline's keyframes are values of the same codecs (read_attributes, `kOfADimension`).
//
// What each attribute is - of which type, between which ends, whose it is to say - is a table: proto::gen::environment.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/int_provider.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server::packs {

// AttributeModifier.OperationId, in its order: what an argument does to what holds without it.
enum class AttributeOp : u8 {
    kOverride,
    kAlphaBlend,
    kAdd,
    kSubtract,
    kMultiply,
    kBlendToGray,
    kMinimum,
    kMaximum,
    kAnd,
    kNand,
    kOr,
    kNor,
    kXor,
    kXnor,
    kAppend,
    kOverlay
};

// MobSpawnSettings: what spawns, by category - WeightedList<SpawnerData>, in the file's order -, and what it costs to be of a
// type.
struct MobSpawns {
    struct Spawner {
        u32 type;
        i32 weight;
        IntProvider count;
        bool operator==(const Spawner&) const = default;
    };
    struct Cost {
        u32 type;
        double charge, budget;
    };
    // (A category that the file does not name has no list, which is not the same as an empty one: an overlay leaves that as it
    // is.)
    bool named[proto::gen::spawning::kCategories] = {};
    std::vector<Spawner> of[proto::gen::spawning::kCategories];
    std::vector<Cost> costs;
};

// What is no number, and is asked for by nobody but whoever compares it (environment_attribute_check): a particle, a music, the
// sounds of a place, the message of a bed.
struct AttributeThing {
    std::vector<u8> said;  // the tag that its codec writes: its type, and its payload
    struct Particle {      // AmbientParticle
        std::vector<u8> said;
        float probability;
        bool operator==(const Particle&) const = default;
    };
    std::vector<Particle> particles;  // of a list of them, which are joined and faded: `said` is empty then
    bool operator==(const AttributeThing&) const = default;
};

// What is said of one attribute.
struct AttributeWord {
    u32 attribute = 0;  // proto::gen::environment::kAttributes
    AttributeOp op = AttributeOp::kOverride;
    float number = 0.0f, alpha = 1.0f;  // of a number; `alpha`: of an alpha blend. Of a blend to gray: brightness, factor
    i32 whole = 0;                      // of a boolean; TriState (true, false, default), MoonPhase, Activity: which; of a bed
                                        // rule: as proto::gen::bed_rule has it
    float colour[4] = {};               // red, green, blue, alpha
    std::shared_ptr<const MobSpawns> spawns{};
    std::shared_ptr<const AttributeThing> thing{};

    bool of_flag(bool subject) const;      // BooleanModifier.apply, and what overrides
    float of_number(float subject) const;  // FloatModifier.apply; AttributeRange.sanitize behind it
};
struct AttributeMap {
    std::vector<AttributeWord> all;
    const AttributeWord* find(u32 attribute) const {  // null: nothing is said of it
        for (const AttributeWord& w : all)
            if (w.attribute == attribute) return &w;
        return nullptr;
    }
};

// Whose map it is: a biome says nothing of what is the same everywhere (EnvironmentAttributeMap.CODEC_ONLY_POSITIONAL), a
// dimension type may (CODEC).
enum class AttributesOf : u8 { kABiome, kADimension };

// The field `key` of `in`, which need not be there ("optionalFieldOf("attributes", EnvironmentAttributeMap.EMPTY)"). A client is
// told of it by NETWORK_CODEC: of those that are its business (Attribute::told). What is wrong is wrong with `in` - but an entry
// of a list of spawns, which goes, and `left_out` hears why ("promotePartial(Util.prefix("Spawn data: ", LOGGER::error))").
AttributeMap read_attributes(const Reading& r, Record& in, std::string_view key, AttributesOf whose,
                             const std::function<void(const std::string&)>& left_out);

// One of these by itself: a value (AttributeType.valueCodec, with the attribute's range), and what a modifier is given
// (AttributeModifier.argumentCodec), of `word.op` - which has to be one that the attribute has: attribute_op, of the name in a
// file. What is wrong is wrong with `in`.
void read_attribute_value(const Reading& r, Record& in, std::string_view key, AttributeWord& word,
                          const std::function<void(const std::string&)>& left_out);
void read_attribute_argument(const Reading& r, Record& in, std::string_view key, AttributeWord& word,
                             const std::function<void(const std::string&)>& left_out);
bool attribute_op(u32 attribute, std::string_view name, AttributeOp& out);
// The attribute of that name, however it is written ("gameplay/monsters_burn"); ~0u: there is none.
u32 attribute_named(std::string_view name);
std::string in_full(std::string_view identifier);  // "minecraft:a" of "a"; what is none stays what it is

// ...and a value as it stands in a tag, which is what somebody types, or a loot table's file is read as (AttributeType.valueCodec
// over NbtOps). False, with `why`.
bool read_attribute_tag(u32 attribute, nbt::Tag tag, AttributeWord& out, std::string& why);

// WeightedList.codec(SpawnerData.CODEC), of what stands at a place: a biome's of a category, a structure's of its own
// (StructureSpawnOverride.spawns). False, and `why`: it is no list, or what it weighs fits no int.
bool read_spawners(const Reading& r, Record::Both at, std::string& why, std::vector<MobSpawns::Spawner>& out,
                   const std::function<void(const std::string&)>& left_out);

// ExtraCodecs.STRING_RGB_COLOR, of a field: "#rrggbb", a number, three of them from 0 to 1. As a client is told it: "#rrggbb".
u32 read_rgb(Record& in, std::string_view key);

}  // namespace server::packs
