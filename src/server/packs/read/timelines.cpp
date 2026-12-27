// SPDX-License-Identifier: GPL-3.0-or-later
// `world_clock/`, `timeline/`, `dimension_type/`: how the time of a world is counted, what goes by it, and what a dimension is
// (WorldClock.DIRECT_CODEC, Timeline.DIRECT_CODEC, DimensionType.DIRECT_CODEC); and what they and the biomes say of the
// attributes of a place, whole (server/packs/environment.hpp). What of that has a row - the program's own do - is written there
// as well.
#include <yyjson.h>

#include <algorithm>
#include <array>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "server/dimensions.hpp"
#include "server/packs/environment.hpp"
#include "server/packs/json.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/spawns.hpp"
#include "server/packs/read/world.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_RAIDS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_TIMELINES_HPP

namespace server::packs {

namespace {

namespace dim = proto::gen::dimension;
namespace env = proto::gen::environment;
namespace attribute = env::attribute;
namespace ghasts = proto::gen::mobs::ghasts;
namespace raids = proto::gen::raids;
namespace reg = proto::gen::reg;
namespace sp = proto::gen::spawning;
namespace tl = proto::gen::timeline;

constexpr std::string_view kType = "dimension_type", kTimeline = "timeline", kClock = "world_clock", kBiome = "worldgen/biome";
constexpr std::string_view kSkyboxes[] = {"none", "overworld", "end"}, kCardinalLights[] = {"default", "nether"};
constexpr std::string_view kInfiniburn[] = {"minecraft:infiniburn_overworld", "minecraft:infiniburn_end",
                                            "minecraft:infiniburn_nether"};  // gen::fire::kInfiniburn, in its order
constexpr i32 kYSize = (1 << 12) - 32, kMaxY = (kYSize >> 1) - 1,
              kMinY = kMaxY - kYSize + 1;  // DimensionType: BlockPos has 12 bits
// What runs in a dimension is gone through with every tick in which somebody asks. (The jar's overworld has 24 tracks.)
constexpr usize kMostTracks = 1024;
constexpr usize kMostMarkers = 4096;
constexpr u32 kMostSaid = 20;  // of what is left out of one file, in the log

// What a client is told of a map whose keys are identifiers: entries that somebody else writes.
class Map {
  public:
    Map() { nbt::Writer(said_).root(nbt::kCompound); }
    base::ByteBuf& said() { return said_; }
    // It is said as `key` of `in`: nothing, where it had no entry at all.
    void say(Record& in, std::string_view key, bool any) {
        nbt::Writer(said_).end_compound();
        in.say(key, any ? std::span<const u8>(said_.data, said_.len) : std::span<const u8>());
    }

  private:
    base::ByteBuf said_;
};

// EasingType.CODEC: a name, or {cubic_bezier: [x1, y1, x2, y2]}.
void read_ease(Record& in, Ease& out) {
    yyjson_val* const its = in.look("ease").json;
    if (!its) return;
    if (yyjson_is_str(its)) {
        if (!ease_named(text_of(its), out)) return void(in.no("Unknown element id: " + std::string(text_of(its))));
        if (text_of(its) != "linear") in.text("ease");
        return;
    }
    yyjson_val* const four = member(its, "cubic_bezier");
    if (!yyjson_is_arr(four) || yyjson_arr_size(four) != 4)
        return void(in.no("ease: Not one of those with a name, nor four numbers of a cubic_bezier"));
    base::ByteBuf said;
    nbt::Writer w(said);
    w.root(nbt::kCompound), w.begin_list("cubic_bezier", nbt::kFloat, 4);
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(four, i, n, one) {
        if (!yyjson_is_num(one)) return void(in.no("ease: Not a number"));
        out.bezier[i] = static_cast<float>(yyjson_get_num(one));
        w.put_float(out.bezier[i]);
    }
    w.end_compound();
    for (const u32 x : {0u, 2u})
        if (!(out.bezier[x] >= 0.0f && out.bezier[x] <= 1.0f))
            return void(in.no(x ? "x2 must be in range [0; 1]" : "x1 must be in range [0; 1]"));
    out.kind = Ease::kBezier;
    in.say("ease", {said.data, said.len});
}

// AttributeTrack.createCodec, KeyframeTrack.mapCodec, validatePeriod.
void read_track(const Reading& r, Record& in, i32 period, AttributeTrack& out,
                const std::function<void(const std::string&)>& left_out) {
    AttributeOp op = AttributeOp::kOverride;
    const std::string name = in.text_or("modifier", "override");
    if (in.good() && !attribute_op(out.attribute, name, op)) return void(in.no("Unknown element id: " + name));
    in.each("keyframes", [&](Record& key) {
        AttributeTrack::Keyframe k{key.whole("ticks", 0), {}};
        k.argument.attribute = out.attribute, k.argument.op = op;
        read_attribute_argument(r, key, "value", k.argument, left_out);
        if (!key.good()) return;
        if (!r.files.may().keep(2 * sizeof k)) return void(key.no("There are more keyframes than are kept"));
        out.heaviest = std::max(out.heaviest, weight_of(k.argument));
        out.keyframes.push_back(std::move(k));
    });
    if (!in.good()) return;
    // KeyframeTrack.validateKeyframes, as it goes through them: it begins with the tick of the last one. So three may be on one
    // tick - but where all there are are, of which it takes two.
    const std::vector<AttributeTrack::Keyframe>& keys = out.keyframes;
    if (keys.empty()) return void(in.no("Keyframes must not be empty"));
    if (!std::ranges::is_sorted(keys, {}, &AttributeTrack::Keyframe::ticks))
        return void(in.no("Keyframes must be ordered by ticks field"));
    i32 last = keys.back().ticks, same = 0;
    for (const AttributeTrack::Keyframe& k : keys) {
        if (keys.size() == 1) break;
        same = k.ticks == last ? same + 1 : 0;
        if (same > 2) return void(in.no("More than 2 keyframes on same tick: " + std::to_string(k.ticks)));
        last = k.ticks;
    }
    if (!period) return read_ease(in, out.ease);
    for (const AttributeTrack::Keyframe& k : keys)  // validatePeriod
        if (k.ticks > period)
            return void(
                in.no("Keyframe at tick " + std::to_string(k.ticks) + " must be in range [0; " + std::to_string(period) + "]"));
    read_ease(in, out.ease);
}

struct Marker {
    std::string name;
    u32 clock;
    i32 ticks, period;
    bool shown;
};

// Timeline.DIRECT_CODEC. (A client is told of its tracks those that are its business: NETWORK_CODEC, filterSyncableTracks.)
bool read_timeline(const Reading& r, const Element& e, std::string& why, TimelineTracks& out, std::vector<Marker>& markers,
                   const std::function<void(const std::string&)>& left_out) {
    Record in(r, e, why);
    out.clock = in.entry("clock", kClock);
    out.period = in.has("period_ticks") ? in.whole("period_ticks", 1) : 0;
    if (!in.good()) return false;
    Map tracks, named;
    if (in.has("tracks")) {
        const Record::Both all = in.look("tracks");
        if (!Record::is_record(all.json)) return in.no("Not a map: tracks");
        const Record::Members said = Record::members_of(all, r.files.may());
        if (r.files.may().over()) return in.no(r.files.may().why());
        bool any = false;
        for (const auto& [key, of_it] : said) {  // (one that is null is a value that no codec takes)
            yyjson_val* const its = of_it.json;
            AttributeTrack& track = out.tracks.emplace_back();
            track.attribute = attribute_named(key);
            if (track.attribute == ~0u)
                return in.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: " +
                             in_full(key));
            const env::Attribute& of = env::kAttributes[track.attribute];
            if (std::ranges::count(out.tracks, track.attribute, &AttributeTrack::attribute) > 1)
                return in.no("Duplicate entry for key: '" + std::string(of.name) + "'");
            any |= of.told;  // (NETWORK_CODEC takes the others away before it looks whether there is any)
            if (e.said && of.told && Record::is_record(its)) nbt::Writer(tracks.said()).begin_compound(of.name);
            std::string wrong;
            bool good, unbound;
            {
                Record its_own(r, its, of_it.tag, wrong, e.said && of.told && Record::is_record(its) ? &tracks.said() : nullptr);
                read_track(r, its_own, out.period, track, left_out);
                good = its_own.good(), unbound = its_own.unbound();
            }
            if (unbound) in.names_nothing();
            if (!good) return in.no(std::string(of.name) + ": " + wrong);
        }
        tracks.say(in, "tracks", any);
    }
    if (in.has("time_markers")) {
        // Codec.unboundedMap(ClockTimeMarker.KEY_CODEC, TimeMarkerInfo.CODEC): "Codec.either(NON_NEGATIVE_INT, FULL_CODEC)", and
        // one that is not shown in commands is written as the number
        const Record::Both all = in.look("time_markers");
        if (!Record::is_record(all.json)) return in.no("Not a map: time_markers");
        nbt::Writer w(named.said());
        const Record::Members said = Record::members_of(all, r.files.may());
        if (r.files.may().over()) return in.no(r.files.may().why());
        bool any = false;
        for (const auto& [key, of_it] : said) {  // (one that is null is a value that no codec takes)
            yyjson_val* const its = of_it.json;
            Marker one{in_full(key), out.clock, 0, out.period, false};
            if (proto::Identifier id; !proto::parse_identifier(one.name, id))
                return in.no("Not a valid resource location: " + std::string(key));
            std::string wrong;
            if (yyjson_is_num(its)) {
                one.ticks = Record::int_of(its);
                if (one.ticks < 0) wrong = "Value must be non-negative: " + std::to_string(one.ticks);
            } else {
                Record full(r, its, of_it.tag, wrong);
                one.ticks = full.whole("ticks", 0), one.shown = full.flag_or("show_in_commands", false);
            }
            if (!wrong.empty()) return in.no("Time Marker " + one.name + ": " + wrong);
            if (one.period && one.ticks >= one.period)
                return in.no("Time Marker " + one.name + " must be in range [0; " + std::to_string(one.period) + ")");
            // Timeline.validateRegistry: a clock has one of a name.
            if (std::ranges::any_of(markers, [&](const Marker& m) { return m.clock == one.clock && m.name == one.name; }))
                return in.no(one.name + " was defined multiple times in " + std::string(r.numbers.of(kClock).name(one.clock)));
            if (markers.size() >= kMostMarkers || !r.files.may().step(markers.size()))
                return in.no("There are more time markers than there is room for");
            if (one.shown) {
                w.begin_compound(one.name);
                w.put_int("ticks", one.ticks), w.put_byte("show_in_commands", 1);
                w.end_compound();
            } else {
                w.put_int(one.name, one.ticks);
            }
            markers.push_back(std::move(one)), any = true;
        }
        named.say(in, "time_markers", any);
    }
    return in.good();
}

// DimensionType.DIRECT_CODEC. `row` has what one is that the program knows, or an overworld's.
bool read_type(const Reading& r, const Element& e, std::string& why, u32 number, const std::vector<TimelineTracks>& timelines,
               dim::Type& row, sp::MonsterLight& light, int& clock, Environment::Type& out,
               const std::function<void(const std::string&)>& left_out) {
    Record in(r, e, why);
    const dim::Type was = row;
    row.fixed_time = in.flag_or("has_fixed_time", false);
    row.has_skylight = in.flag("has_skylight"), row.has_ceiling = in.flag("has_ceiling");
    row.dragon_fight = in.flag("has_ender_dragon_fight");
    row.coordinate_scale = in.real("coordinate_scale");
    if (in.good() && !(row.coordinate_scale >= 9.999999747378752e-6 && row.coordinate_scale <= 3.0e7))
        return in.no("Value outside of range [9.999999747378752E-6:3.0E7] (coordinate_scale)");
    row.min_y = in.whole("min_y", kMinY, kMaxY), row.height = in.whole("height", 16, kYSize);
    row.logical_height = in.whole("logical_height", 0, kYSize);
    std::string tag;
    const std::vector<u32> burns = in.entries("infiniburn", "block", &tag);
    row.ambient_light = in.number("ambient_light");
    constexpr std::string_view kLight = "monster_spawn_light_level";
    if (in.good() && !in.has(kLight)) return in.no("No key " + std::string(kLight));
    if (in.good()) read_int_provider(r, in, in.look(kLight), why, out.monster_light);
    if (in.good()) {  // IntProviders.codec(0, 15): by what it comes to, whatever ends are written
        const i32 least = out.monster_light.least(), most = out.monster_light.most();
        const std::string ends = " [" + std::to_string(least) + "-" + std::to_string(most) + "]";
        if (least < 0) return in.no("Value provider too low: 0" + ends);
        if (most > 15) return in.no("Value provider too high: 15" + ends);
        say_int_provider(in, kLight, out.monster_light);
    }
    const i32 block_light = in.whole("monster_spawn_block_light_limit", 0, 15);
    in.one_of_or("skybox", kSkyboxes, 1), in.one_of_or("cardinal_light", kCardinalLights, 0);
    out.attributes = read_attributes(r, in, "attributes", AttributesOf::kADimension, left_out);
    out.timelines = in.entries_or_none("timelines", kTimeline);
    clock = in.has("default_clock") ? static_cast<int>(in.entry("default_clock", kClock)) : tl::kNoClock;
    if (!in.good()) return false;
    // DimensionType's constructor.
    if (row.min_y + row.height > kMaxY + 1) return in.no("min_y + height cannot be higher than: " + std::to_string(kMaxY + 1));
    if (row.logical_height > row.height) return in.no("logical_height cannot be higher than height");
    if (row.height % 16 != 0) return in.no("height has to be multiple of 16");
    if (row.min_y % 16 != 0) return in.no("min_y has to be a multiple of 16");
    // (docs/data-packs-design.md, W7. A type that no dimension is of may be as high as it likes: overworld_caves.)
    if (std::ranges::count(kDimensions, number, &DimensionRow::type) && (row.min_y != was.min_y || row.height != was.height))
        return in.no("A dimension that lies from " + std::to_string(row.min_y) + " to " + std::to_string(row.min_y + row.height) +
                     ": this server has it from " + std::to_string(was.min_y) + " to " + std::to_string(was.min_y + was.height) +
                     " alone, so far");
    usize tracks = 0;
    for (const u32 t : out.timelines) tracks += timelines[t].tracks.size();
    if (tracks > kMostTracks || !r.files.may().keep(4 * out.timelines.size()))
        return in.no("Its timelines have more tracks than are followed: " + std::to_string(tracks));
    const bool plain = out.monster_light.kind == IntProvider::kConstant || out.monster_light.kind == IntProvider::kUniform;
    light = {static_cast<signed char>(block_light), static_cast<signed char>(plain ? out.monster_light.min : 1),
             static_cast<signed char>(plain ? out.monster_light.max : 0)};
    const auto named = std::ranges::find(kInfiniburn, tag);
    row.infiniburn = named != std::end(kInfiniburn) ? static_cast<u8>(named - std::begin(kInfiniburn)) : dim::kOwnInfiniburn;
    if (row.infiniburn == dim::kOwnInfiniburn) {
        out.infiniburn.registry = "minecraft:block", out.infiniburn.tag = tag;
        out.infiniburn.of({burns.begin(), burns.end()});
    }
    row.has_day = std::ranges::count(out.timelines, reg::timeline::kDay) != 0;
    row.has_moon = std::ranges::count(out.timelines, reg::timeline::kMoon) != 0;
    return true;
}

// What a biome says of the attributes, out of its file, which is otherwise read elsewhere (read/biomes.cpp: it says what is
// wrong).
void read_biome(const Reading& r, const Resources::Resource& file, Reading::Buffers& buffers, AttributeMap& out) {
    std::string why;
    if (!r.read(file, buffers, why)) return;
    Record in(r, buffers.json.root(), buffers.doc.root(), why);
    AttributeMap its = read_attributes(r, in, "attributes", AttributesOf::kABiome, [](const std::string&) {});
    if (in.good() && r.files.may().keep(its.all.size() * sizeof(AttributeWord))) out = std::move(its);
}

// Whether what a biome says of an attribute has a row (environment::kSays, spawning::kSpawns, kCreatureChance), or is asked by
// nobody here: a client's.
bool has_a_row(const AttributeWord& word) {
    if (std::ranges::count(env::kAsked, word.attribute)) return true;
    if (word.attribute == attribute::kGameplayNaturalMobSpawns ||
        word.attribute == attribute::kGameplayCreatureWorldGenSpawnProbability)
        return true;
    return env::kAttributes[word.attribute].name.starts_with("minecraft:visual/")
               ? word.attribute != attribute::kVisualCloudColor && word.attribute != attribute::kVisualCloudHeight &&
                     word.attribute != attribute::kVisualSunAngle && word.attribute != attribute::kVisualMoonPhase
               : env::kAttributes[word.attribute].name.starts_with("minecraft:audio/");
}

std::shared_ptr<Environment> read_all(const Reading& r, base::LiveRows* rows) {
    auto out = std::make_shared<Environment>();
    const auto log_of = [&r](const Element& e, u32& said) {
        return [&r, &e, &said](const std::string& what) {
            if (++said > kMostSaid) return;
            LOG_ERROR("%s of %s: %s: it is left out", std::string(e.id).c_str(), r.files.pack_of(e.file).id.c_str(),
                      what.c_str());
        };
    };
    r.each(kClock, [&](const Element& e, std::string& why) { return Record(r, e, why).good(); });  // MapCodec.unitCodec

    // (By number, for a set of them is of numbers; and none of what is wrong is run.)
    const Numbers::Of &timelines = r.numbers.of(kTimeline), &types = r.numbers.of(kType), &biomes = r.numbers.of(kBiome);
    std::vector<Marker> markers;
    out->timelines.resize(timelines.count());
    r.each(kTimeline, [&](const Element& e, std::string& why) {
        u32 said = 0;
        TimelineTracks its;
        const usize before = markers.size();
        if (!read_timeline(r, e, why, its, markers, log_of(e, said))) return markers.resize(before), false;
        out->timelines[timelines.find(e.id)] = std::move(its);
        return true;
    });

    auto type_rows = r.rows<dim::Type>(kType, dim::jar::kTypes, dim::jar::kTypes[reg::dimension_type::kOverworld]);
    auto lights =
        r.rows<sp::MonsterLight>(kType, sp::jar::kMonsterLight, sp::jar::kMonsterLight[reg::dimension_type::kOverworld]);
    auto clocks = r.rows<int>(kType, tl::jar::kDefaultClock, tl::kNoClock);
    out->types.resize(types.count());
    std::vector<u8> there(types.count());
    r.each(kType, [&](const Element& e, std::string& why) {
        u32 said = 0;
        const u32 at = types.find(e.id);
        there[at] = 1;
        return read_type(r, e, why, at, out->timelines, type_rows[at], lights[at], clocks[at], out->types[at], log_of(e, said));
    });
    // (A dimension there is has one of these: one that a filter has taken is a world that is made of nothing.)
    for (const DimensionRow& d : kDimensions)
        if (!there[d.type])
            r.problems.wrong(kType, "Unbound values in registry ResourceKey[minecraft:root / minecraft:dimension_type]: [" +
                                        std::string(reg::dimension_type::kNames[d.type]) + "]");

    out->biomes.resize(biomes.count());
    bool rows_have_it = true;
    Reading::Buffers buffers;
    r.files.each(kBiome, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
        const u32 at = biomes.find(id);
        if (at >= out->biomes.size()) return;
        read_biome(r, stack.back(), buffers, out->biomes[at]);
        if (!r.files.own(stack.back())) rows_have_it = rows_have_it && std::ranges::all_of(out->biomes[at].all, has_a_row);
    });
    // (Of the tags that a type names only those of timelines: what is in `#infiniburn_nether` its readers know by themselves.)
    const bool other_timelines = std::ranges::any_of(r.changed_tags_of(kType), [](std::string_view tag) {
        return proto::Tags::of_the_jar().find("minecraft:timeline", tag) != nullptr;
    });
    out->beyond_the_rows = !rows_have_it || r.files.touched(kType) || r.files.touched(kTimeline) || other_timelines;
    if (!rows) return out;

    // What the rows have of the attributes of a dimension: what it says itself, no biome and no hour.
    std::vector<ghasts::Clouds> clouds;
    std::vector<unsigned char> raid_may_start;
    for (u32 t = 0; t < types.count(); ++t) {
        if (!there[t]) {  // (one of the jar's that nobody is in: its rows stay)
            clouds.push_back(ghasts::jar::kClouds[t]), raid_may_start.push_back(raids::jar::kCanStart[t]);
            continue;
        }
        const auto its = [&](u32 of) { return static_value(*out, t, of, ~0u); };
        const auto flag = [&](u32 of) { return its(of).whole != 0; };
        dim::Type& row = type_rows[t];
        row.fast_lava = flag(attribute::kGameplayFastLava), row.water_evaporates = flag(attribute::kGameplayWaterEvaporates);
        row.bed_rules[0] = static_cast<u16>(its(attribute::kGameplayBedRule).whole);
        row.bed_rules[1] = static_cast<u16>(its(attribute::kGameplayStrawBedRule).whole);
        row.snow_golem_melts = flag(attribute::kGameplaySnowGolemMelts);
        row.piglins_zombify = flag(attribute::kGameplayPiglinsZombify);
        row.nether_portal_spawns_piglins = flag(attribute::kGameplayNetherPortalSpawnsPiglin);
        row.anchors_work = flag(attribute::kGameplayRespawnAnchorWorks);
        row.sky_light_level = its(attribute::kGameplaySkyLightLevel).number;
        const bool any = its(attribute::kVisualCloudColor).colour[3] != 0.0f;
        clouds.push_back({any, any ? its(attribute::kVisualCloudHeight).number : 0.0f});
        raid_may_start.push_back(flag(attribute::kGameplayCanStartRaid));
    }
    std::vector<tl::Timeline> timeline_rows;
    for (const TimelineTracks& t : out->timelines) timeline_rows.push_back({t.clock, t.period});
    std::ranges::sort(markers, {}, [](const Marker& m) { return std::pair(std::string_view(m.name), m.clock); });
    std::vector<tl::Marker> marker_rows;
    out->marker_names.reserve(markers.size());
    for (Marker& m : markers) {
        out->marker_names.push_back(std::move(m.name));
        marker_rows.push_back({out->marker_names.back(), m.clock, m.ticks, m.period, m.shown});
    }
    rows->take(dim::kTypes, std::move(type_rows)), rows->take(sp::kMonsterLight, std::move(lights));
    rows->take(tl::kDefaultClock, std::move(clocks)), rows->take(ghasts::kClouds, std::move(clouds));
    rows->take(raids::kCanStart, std::move(raid_may_start));
    rows->take(tl::kTimelines, std::move(timeline_rows)), rows->take(tl::kMarkers, std::move(marker_rows));
    return out;
}

}  // namespace

void read_environment(const Reading& r, Once& out) {
    if (!r.wants(kType) && !r.wants(kTimeline) && !r.wants(kClock) && !r.wants(kBiome)) return;
    out.environment = read_all(r, &out.rows);
}

// What spawns by itself in a dimension that has a say in it, as rows (Environment::Type::spawn_rows): behind all other readers,
// for they lie behind the biomes' own.
void lay_spawns(const Reading& r, Once& out) {
    if (!out.environment || !out.environment->beyond_the_rows) return;
    constexpr usize kMostTimes = 256;
    constexpr u32 kOf = attribute::kGameplayNaturalMobSpawns, kChance = attribute::kGameplayCreatureWorldGenSpawnProbability;
    Allowance& may = r.files.may();
    auto all = std::make_shared<Environment>(*out.environment);
    const std::span<const sp::List[sp::kCategories]> spawns_now = so_far(out, sp::kSpawns);
    std::vector<std::array<sp::List, sp::kCategories>> spawns(spawns_now.size());
    for (usize b = 0; b < spawns_now.size(); ++b) std::ranges::copy(spawns_now[b], spawns[b].begin());
    const auto as_they_are = [&](const auto& table) {
        const auto its = so_far(out, table);
        return std::vector<std::remove_cvref_t<decltype(its[0])>>(its.begin(), its.end());
    };
    auto costs_of = as_they_are(sp::kCostsOf);
    auto costs = as_they_are(sp::kCosts);
    auto chances = as_they_are(sp::kCreatureChance);
    const usize biomes = all->biomes.size();
    if (spawns.size() != biomes || costs_of.size() != biomes || chances.size() != biomes) return;
    bool any = false;
    for (const DimensionRow& d : kDimensions) {
        Environment::Type& type = all->types[d.type];
        std::vector<const AttributeTrack*> tracks;
        usize times = 1;
        for (const u32 t : type.timelines)
            for (const AttributeTrack& track : all->timelines[t].tracks)
                if (track.attribute == kOf && times <= kMostTimes) tracks.push_back(&track), times *= track.keyframes.size();
        if (tracks.empty() && !type.attributes.find(kOf) && !type.attributes.find(kChance)) continue;
        // (Each list is one laid over the other, a track after the other.)
        const auto weight = [](const AttributeWord* word) { return word ? weight_of(*word) : 0; };
        u64 each = 1 + weight(type.attributes.find(kOf)), of_biomes = 0;
        for (const AttributeTrack* const t : tracks) each += 1 + t->heaviest;
        for (const AttributeMap& biome : all->biomes) of_biomes += weight(biome.find(kOf));
        if (times > kMostTimes || !may.step((1 + times) * (biomes * each * 4 + of_biomes * 4)) ||
            !may.keep((1 + times) * biomes * (sizeof spawns[0] + sizeof costs_of[0] + sizeof(float))))
            return r.problems.wrong(kType,
                                    "What spawns in " + std::string(d.name) + " by its timelines is more than there is room for");
        type.spawn_rows = static_cast<u32>(spawns.size());
        any = true;
        const auto lay = [&](const AttributeValue& its, float chance) {
            auto& lists = spawns.emplace_back();
            costs_of.push_back({static_cast<unsigned>(costs.size()), 0});
            chances.push_back(chance);
            if (!its.spawns) return;
            for (u32 c = 0; c < sp::kCategories; ++c) lists[c] = spawn_lists_of(out).of(its.spawns->of[c], may);
            for (const MobSpawns::Cost& c : its.spawns->costs) costs.push_back({static_cast<u16>(c.type), c.charge, c.budget});
            costs_of.back().count = static_cast<unsigned>(its.spawns->costs.size());
            may.keep(its.spawns->costs.size() * sizeof(sp::Cost));
        };
        for (usize time = 0; time <= (tracks.empty() ? 0 : times) && !may.over();
             ++time) {  // (nought: what no hour has a say in)
            for (u32 b = 0; b < biomes; ++b) {
                AttributeValue its = static_value(*all, d.type, kOf, b);
                for (usize left = time ? time - 1 : 0, t = 0; time && t < tracks.size(); left /= tracks[t]->keyframes.size(), ++t)
                    apply(tracks[t]->keyframes[left % tracks[t]->keyframes.size()].argument, its);
                lay(its, static_value(*all, d.type, kChance, b).number);
            }
        }
    }
    if (!any) return;
    out.rows.take(sp::kSpawns, std::move(spawns)), out.rows.take(sp::kCostsOf, std::move(costs_of));
    out.rows.take(sp::kCosts, std::move(costs)), out.rows.take(sp::kCreatureChance, std::move(chances));
    out.environment = std::move(all);
}

const std::shared_ptr<const Environment>& environment_of_the_jar() {
    // (Never taken down: a level's Surroundings point into it.)
    static const std::shared_ptr<const Environment>& made = *new std::shared_ptr<const Environment>([] {
        std::vector<Pack> on(1);
        on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
        const Resources files(std::move(on), [](std::string_view folder) {
            return folder == kType || folder == kTimeline || folder == kClock || folder == kBiome;
        });
        const Numbers numbers;
        const Compilation no_lines;
        Problems problems(files);
        return read_all({files, numbers, problems, no_lines}, nullptr);
    }());
    return made;
}

}  // namespace server::packs
