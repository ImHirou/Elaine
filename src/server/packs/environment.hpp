// SPDX-License-Identifier: GPL-3.0-or-later
// The attributes of a place (EnvironmentAttributeSystem, net.minecraft.world.attribute, 26.3): what the light of the sky is down
// by, whether a monster burns, what a villager is about - of a dimension, a biome, an hour and the weather, one laid over the
// other:
//
//   the attribute's default, or what the dimension's type says           (DimensionType.attributes)
//   what the biome says, at a place                                      (Biome.getAttributes)
//   each timeline of the dimension's that has a track of it, by its clock (Timeline, KeyframeTrackSampler)
//   rain and thunder, where there is weather                             (WeatherAttributes)
//
// **This is the general way, and without a data pack no tick takes it** (docs/conventions/time.md, "The attributes of a place"):
// what the jar's files come to is constants and the functions of server/clock.hpp, which are held to this by a test
// (tests/unit/packs/environment_test.cpp). It is taken where a pack says something of a dimension type, a timeline, or an
// attribute that no row of a biome has; where a test's environment lets more timelines run; and by whoever names an attribute:
// the number `environment_attribute`, the condition `environment_attribute_check`.
#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/types.hpp"
#include "server/clock.hpp"
#include "server/packs/attributes.hpp"

namespace server::packs {

// ---------------------------------------------------------------------------- as it is written

// EasingType: one of the thirty-two that have a name, or a cubic bezier.
struct Ease {
    u8 kind = 1;  // its place in kEases (environment.cpp): 0 constant, 1 linear; kBezier
    float bezier[4] = {};
    static constexpr u8 kBezier = 255;

    float of(float x) const;
};
// The ease of that name; false: there is none.
bool ease_named(std::string_view name, Ease& out);

// AttributeTrack: at what tick which argument is given to the modifier. (`op` is in each of them.)
struct AttributeTrack {
    struct Keyframe {
        i32 ticks;
        AttributeWord argument;
    };
    u32 attribute = 0;
    Ease ease;
    std::vector<Keyframe> keyframes;  // never empty; in order
    u64 heaviest = 0;                 // the most that weight_of makes of an argument
};
struct TimelineTracks {
    u32 clock = 0;
    i32 period = 0;  // 0: it does not repeat
    std::vector<AttributeTrack> tracks;
};

// All there is, by the numbers of the registries. Read once, and never changed.
struct Environment {
    struct Type {
        AttributeMap attributes{};
        std::vector<u32> timelines{};  // in the order of the set: DimensionType.timelines, by the tags of the start
        // DimensionType.monsterSpawnLightTest, and `infiniburn` where it is none of the jar's three tags
        // (dimension::kOwnInfiniburn).
        IntProvider monster_light{};
        NamedSet infiniburn{};
        // What spawns by itself (NATURAL_MOB_SPAWNS) is rows, by the biome: spawning::kSpawns, kCostsOf, kCreatureChance. Of a
        // dimension that has a say in it - its type, or a timeline of its - those tables have as many rows as there are biomes
        // once more from here on, of its type over which the biome's word lies; and behind them as many again for each thing its
        // timelines come to say (Surroundings::spawn_rows). 0: it has none, and the biomes' own hold.
        u32 spawn_rows = 0;
    };
    std::vector<TimelineTracks> timelines;  // minecraft:timeline
    std::vector<Type> types;                // minecraft:dimension_type
    std::vector<AttributeMap> biomes;       // minecraft:worldgen/biome
    std::vector<std::string> marker_names;  // what the rows of timeline::kMarkers name
    // The program's rows and constants do not have all that these say: a game goes by this (Surroundings), not by them.
    bool beyond_the_rows = false;
};

// Of the jar's files alone: read when somebody first asks, and kept for good. (Of a server whose packs have nothing to say of any
// of the three kinds: with those that have there is one of the packs'.)
const std::shared_ptr<const Environment>& environment_of_the_jar();

// ---------------------------------------------------------------------------- what it comes to

// What an attribute is somewhere: of its kind (proto::gen::environment::Kind) what an AttributeWord has.
struct AttributeValue {
    float number = 0.0f;
    i32 whole = 0;
    float colour[4] = {};
    std::shared_ptr<const MobSpawns> spawns;
    std::shared_ptr<const AttributeThing> thing;
};
AttributeValue default_value(u32 attribute);  // EnvironmentAttribute.defaultValue
void apply(const AttributeWord& word, AttributeValue& subject);
// What a word holds that is copied with it, where that is no number: some fifty nanoseconds each.
u64 weight_of(const AttributeWord& word);
// "value.equals(actual)": floats by their bits. (Of what spawns, which no record is, never.)
bool same_value(u32 attribute, const AttributeValue& a, const AttributeValue& b);
AttributeValue value_of(const AttributeWord& word);  // what an override makes of anything

// What of it does not change with the hour nor the weather: a biome's word over the dimension's. By it a chunk is populated as it
// is made (WorldGenRegion.environmentAttributes: addStaticLayers), on whichever thread. `biome`: ~0u: none.
AttributeValue static_value(const Environment& of, u32 type, u32 attribute, u32 biome);

// EnvironmentAttributeSystem of one level: a game's own. What a track holds at a tick is worked out when it is first asked in
// that tick (invalidateTickCache).
class Surroundings {
  public:
    // What of the level it goes by, which is there for as long as this is: its clocks, how hard it rains, and thunders
    // (Level.rainLevel, thunderLevel - null: it has no weather).
    struct Level {
        const Clock* clocks;
        const float *rain = nullptr, *thunder = nullptr;
    };
    // `more`: timelines that run beside the type's (TestEnvironmentDefinition.Timelines), behind the weather.
    Surroundings(std::shared_ptr<const Environment> of, u32 type, const Level& level, std::span<const u32> more = {});
    ~Surroundings();

    void next_tick() { ++now_; }  // ...or a clock was changed

    // Whether a biome has a say: then `biome` is that of the place - of the cell of four blocks it is in, or of the block itself
    // for what spawns (isFullResolutionBiomes) -, and else it is not looked at.
    bool by_biome(u32 attribute) const { return of_[attribute].by_biome; }
    AttributeValue value(u32 attribute, u32 biome = ~0u);
    // What that is to work out at the most, in units of LootWork: for whoever asks because a line of a stranger's says so.
    u64 cost(u32 attribute, u32 biome = ~0u) const;
    // ...of a number, and of what is `whole`.
    float number(u32 attribute, u32 biome = ~0u);
    i32 whole(u32 attribute, u32 biome = ~0u);
    bool flag(u32 attribute, u32 biome = ~0u) { return whole(attribute, biome) != 0; }

    // Where the rows of what spawns by itself begin at this hour, to which a biome's number is added; and those by which a chunk
    // is populated as it is made (Environment::Type::spawn_rows).
    u32 spawn_rows();
    u32 spawn_rows_as_made() const;

    const Environment& environment() const { return *environment_; }

  private:
    struct Track;
    struct Attribute {
        AttributeValue base;
        bool by_biome = false, by_weather = false, cached = false;
        u32 cached_at = 0;
        std::vector<Track> tracks;  // those from `behind` on come behind the weather
        u32 behind = 0;
        u64 cost = 0;        // of the tracks
        AttributeValue now;  // where no biome has a say: of the tick `cached_at`
    };
    void work_out(u32 attribute, u32 biome, AttributeValue& out);
    const AttributeValue& at(u32 attribute, u32 biome);

    std::shared_ptr<const Environment> environment_;
    u32 type_;
    Level level_;
    u32 now_ = 0;
    std::vector<Attribute> of_;
    AttributeValue scratch_;
};

}  // namespace server::packs
