// SPDX-License-Identifier: GPL-3.0-or-later
// Material rules and conditions out of the files (net.minecraft.world.level.levelgen.material, 26.4), and the rows a world has of
// them (proto::gen::worldgen::kMaterialRules). A rule is read once and made into rows for each preset that goes by it: its
// heights are counted from the bottom, the top and the sea of a world (VerticalAnchor), and its veins are functions of that
// world's compiler.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/read/density.hpp"
#include "server/packs/record.hpp"
#include "worldgen/compile.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace server::packs {

// VerticalAnchor: a height counted from somewhere.
struct Anchor {
    enum From : u8 { kAbsolute, kAboveBottom, kBelowTop, kSeaLevel } from = kAbsolute;
    i32 at = 0;
};
// VerticalAnchor.Context: what of a level its generator fills, and its sea.
struct GeneratedHeights {
    i32 min_y, height, sea_level;
    i32 y(Anchor a) const;  // resolveY
};
// VerticalAnchor.CODEC, of a field.
Anchor read_anchor(const Reading& r, Record& in, std::string_view key);
// BlockState.CODEC, of a field: a block's name - it is its default state -, or {id, properties}.
u16 read_block_state(Record& in, std::string_view key);

// The rows of the material rules of all presets, while some are added behind those there are.
struct MaterialRows {
    std::vector<proto::gen::worldgen::MaterialRule> rules;
    std::vector<u16> children;
    std::vector<proto::gen::worldgen::MaterialCondition> conditions;
    std::vector<u16> biomes;
    std::vector<proto::gen::worldgen::OreVein> veins;
    std::vector<proto::gen::worldgen::Hash> names;
    std::vector<std::string> name_text;

    static MaterialRows of_the_jar();
    // Preset::default_block: what a rule gives whatever its conditions say - or air, of one that may give nothing.
    u16 given_always(u32 rule) const;
};

class RuleReader {
  public:
    static constexpr u32 kNone = ~0u;

    RuleReader(const Reading& r, FunctionReader& functions) : r_(r), functions_(functions) {}

    // Every file of worldgen/material_rule and worldgen/material_condition. One that is none is a problem.
    void read_all();

    // MaterialRule.CODEC, of a field: an entry's name, or one that is written out. Its number here; kNone, and `in` has what is
    // wrong.
    u32 rule(Record& in, std::string_view key);

    // MaterialRule.compile, for one world: the row the rule begins at. False, with `why`: vanilla ends in an exception with its
    // first chunk, or it is more than there is room for. `nether`: whether a condition samples one of the nether's two noises
    // (Preset::nether_noises), which it does as any other.
    struct World {
        GeneratedHeights heights;
        worldgen::Compiler& functions;
        MaterialRows& out;
        bool nether = false;
    };
    bool compile(u32 rule, World& world, u16& root, std::string& why) const;

  private:
    enum class Kind : u8 { kSequence, kCondition, kBlock, kBandlands, kOreVein, kNamed };
    struct Rule {
        Kind kind = Kind::kBandlands;
        u16 state = 0;                           // kBlock
        u32 a = kNone, b = kNone;                // kCondition: the condition, the rule; kNamed: the entry
        std::vector<u32> rules;                  // kSequence
        proto::gen::worldgen::OreVein vein{};    // kOreVein: its blocks, and...
        u32 density = 0, richness = 0, gap = 0;  // ...its functions
    };
    struct Condition {
        proto::gen::worldgen::ConditionOp op{};
        bool named = false;  // it is another's name: `a`
        u8 flag = 0;
        i32 i0 = 0, i1 = 0;
        u32 a = kNone;  // kNot: what is turned about; a name's entry
        double d0 = 0.0, d1 = 0.0;
        Anchor low, high;
        std::string name;  // of a vertical gradient; of a noise's threshold: a noise that is none
        std::vector<u32> biomes;
    };
    u32 rule_at(Record& in, yyjson_val* its);
    u32 condition(Record& in, std::string_view key);
    u32 rule_written_out(Record& its);
    u32 condition_written_out(Record& its);
    bool charge(Record& in);
    u32 rule_row(u32 rule, World& world, u32 deep, std::string& why) const;
    u32 condition_row(u32 condition, World& world, u32 deep, std::string& why) const;

    const Reading& r_;
    FunctionReader& functions_;
    std::vector<Rule> rules_;
    std::vector<Condition> conditions_;
    std::vector<u32> named_rules_, named_conditions_;  // by the entry's number: ours, or kNone
};

}  // namespace server::packs
