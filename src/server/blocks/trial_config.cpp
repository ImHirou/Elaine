// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/blocks/trial_config.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "base/log.hpp"
#include "proto/entity_codec.hpp"
#include "proto/wire.hpp"
#include "server/save/tag_values.hpp"

#include "proto/gen/current.hpp"
#include PROTO_GEN_TRIALS_HPP

namespace server {

namespace rows = proto::gen::trials;

namespace {

constexpr std::string_view kConsumables = "minecraft:spawners/trial_chamber/consumables",
                           kKey = "minecraft:spawners/trial_chamber/key",
                           kOminousItems = "minecraft:spawners/trial_chamber/items_to_drop_when_ominous";

// Codec.intRange behind optionalFieldOf
i32 int_in(nbt::Tag in, std::string_view name, i32 lo, i32 hi, i32 fallback) {
    const nbt::Tag t = in.get(name);
    const i32 v = t.numeric() ? t.as_int() : fallback;
    return v >= lo && v <= hi ? v : fallback;
}
// Codec.floatRange(0.0f, Float.MAX_VALUE), which compares as Float.compareTo does: -0 is less than nought, and what is no
// number more than any.
float float_from_nought(nbt::Tag in, std::string_view name, float fallback) {
    const nbt::Tag t = in.get(name);
    const float v = t.numeric() ? t.as_float() : fallback;
    return std::isfinite(v) && !std::signbit(v) ? v : fallback;
}
bool same(float a, float b) { return std::bit_cast<u32>(a) == std::bit_cast<u32>(b); }
bool same(const std::vector<WeightedTable>& a, const std::vector<WeightedTable>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const WeightedTable& x, const WeightedTable& y) { return x.weight == y.weight && x.table == y.table; });
}
const TrialConfig& defaults() {
    static const TrialConfig kDefault;
    return kDefault;
}

// TrialSpawnerConfig.CODEC, behind optionalFieldOf: the name of an entry, or a config written out. A name of none is the
// default.
void read_ref(nbt::Tag t, TrialConfigRef& out) {
    out = {};
    if (t.type == nbt::kString)
        out.entry = find_trial_config(loot_table_key(t));
    else
        read_trial_config(t, out.own);
}
void write_ref(const TrialConfigRef& ref, std::string_view name, nbt::Writer& w) {
    if (ref.entry >= 0) return w.put_string(name, trial_config_name(static_cast<u32>(ref.entry)));
    if (ref.own.is_default()) return;
    w.begin_compound(name);
    write_trial_config(ref.own, w);
    w.end_compound();
}

}  // namespace

TrialConfig::TrialConfig() : eject{{std::string(kConsumables), 1}, {std::string(kKey), 1}}, ominous_items(kOminousItems) {}

// "(int) Math.floor((double) (totalMobs + totalMobsAddedPerPlayer * (float) additionalPlayers))"
i32 TrialConfig::target_total(u32 additional_players) const {
    return proto::floor_int(static_cast<double>(total_mobs + total_added * static_cast<float>(additional_players)));
}
i32 TrialConfig::target_simultaneous(u32 additional_players) const {
    return proto::floor_int(static_cast<double>(simultaneous_mobs + simultaneous_added * static_cast<float>(additional_players)));
}

bool TrialConfig::is_default() const {
    const TrialConfig& d = defaults();
    return potentials.empty() && spawn_range == d.spawn_range && same(total_mobs, d.total_mobs) &&
           same(simultaneous_mobs, d.simultaneous_mobs) && same(total_added, d.total_added) &&
           same(simultaneous_added, d.simultaneous_added) && ticks_between_spawn == d.ticks_between_spawn &&
           same(eject, d.eject) && ominous_items == d.ominous_items;
}

bool read_trial_config(nbt::Tag t, TrialConfig& out) {
    out = {};
    if (t.type != nbt::kCompound) return false;
    out.spawn_range = int_in(t, "spawn_range", 1, 128, out.spawn_range);
    out.total_mobs = float_from_nought(t, "total_mobs", out.total_mobs);
    out.simultaneous_mobs = float_from_nought(t, "simultaneous_mobs", out.simultaneous_mobs);
    out.total_added = float_from_nought(t, "total_mobs_added_per_player", out.total_added);
    out.simultaneous_added = float_from_nought(t, "simultaneous_mobs_added_per_player", out.simultaneous_added);
    out.ticks_between_spawn = int_in(t, "ticks_between_spawn", 0, INT32_MAX, out.ticks_between_spawn);
    read_spawns(t.get("spawn_potentials"), out.potentials);
    if (const nbt::Tag list = t.get("loot_tables_to_eject"); list.collection()) {
        out.eject.clear();
        u64 total = 0;
        for (const nbt::Tag e : list.elements()) {
            if (e.type != nbt::kCompound) continue;
            std::string table = loot_table_key(e.get("data"));
            if (table.empty() || !takes_weight(e.get("weight"), total)) continue;
            out.eject.push_back({std::move(table), e.get("weight").as_int()});
        }
    }
    if (std::string items = loot_table_key(t.get("items_to_drop_when_ominous")); !items.empty())
        out.ominous_items = std::move(items);
    return true;
}

void write_trial_config(const TrialConfig& c, nbt::Writer& w) {
    const TrialConfig& d = defaults();
    if (c.spawn_range != d.spawn_range) w.put_int("spawn_range", c.spawn_range);
    if (!same(c.total_mobs, d.total_mobs)) w.put_float("total_mobs", c.total_mobs);
    if (!same(c.simultaneous_mobs, d.simultaneous_mobs)) w.put_float("simultaneous_mobs", c.simultaneous_mobs);
    if (!same(c.total_added, d.total_added)) w.put_float("total_mobs_added_per_player", c.total_added);
    if (!same(c.simultaneous_added, d.simultaneous_added))
        w.put_float("simultaneous_mobs_added_per_player", c.simultaneous_added);
    if (c.ticks_between_spawn != d.ticks_between_spawn) w.put_int("ticks_between_spawn", c.ticks_between_spawn);
    if (!c.potentials.empty()) write_spawns(w, "spawn_potentials", c.potentials);
    if (!same(c.eject, d.eject)) {
        w.begin_list("loot_tables_to_eject", nbt::kCompound, static_cast<u32>(c.eject.size()));
        for (const WeightedTable& e : c.eject) {
            w.begin_compound();
            w.put_string("data", e.table);
            w.put_int("weight", e.weight);
            w.end_compound();
        }
    }
    if (c.ominous_items != d.ominous_items) w.put_string("items_to_drop_when_ominous", c.ominous_items);
}

// ---------------------------------------------------------------------------- the registry

namespace {
std::shared_ptr<const TrialConfigs>& of_the_packs() {
    static std::shared_ptr<const TrialConfigs>& configs = *new std::shared_ptr<const TrialConfigs>;
    return configs;
}
}  // namespace
void set_trial_configs(std::shared_ptr<const TrialConfigs> all) { of_the_packs() = std::move(all); }

u32 trial_configs() {
    const TrialConfigs* const packs = of_the_packs().get();
    return static_cast<u32>(packs ? packs->all.size() : std::size(rows::kConfigs));
}
std::string_view trial_config_name(u32 entry) {
    const TrialConfigs* const packs = of_the_packs().get();
    return packs ? std::string_view(packs->all[entry].name) : rows::kConfigs[entry].name;
}

const TrialConfig& trial_config(u32 entry) {
    if (const TrialConfigs* const packs = of_the_packs().get()) return packs->all[entry].config;
    // (Read once, by the reader of a config that a tag has written out, and never changed: every game's thread asks.)
    static const std::vector<TrialConfig> kAll = [] {
        std::vector<TrialConfig> all(std::size(rows::kConfigs));
        for (usize i = 0; i < all.size(); ++i) {
            nbt::Doc doc;
            const std::span<const u8> tag{rows::kTags + rows::kConfigs[i].at, rows::kConfigs[i].len};
            if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
                !read_trial_config(doc.root(), all[i]))
                LOG_ERROR("the trial spawner config %s does not read", std::string(rows::kConfigs[i].name).c_str());
        }
        return all;
    }();
    return kAll[entry];
}

// (Asked once a spawner, as its tag is read.)
i32 find_trial_config(std::string_view name) {
    if (const TrialConfigs* const packs = of_the_packs().get()) {
        const auto at = packs->by_name.find(name);
        return at != packs->by_name.end() ? static_cast<i32>(at->second) : -1;
    }
    const auto* const at = std::ranges::lower_bound(rows::kConfigs, name, {}, &rows::Config::name);
    return at != std::end(rows::kConfigs) && at->name == name ? static_cast<i32>(at - rows::kConfigs) : -1;
}

// ---------------------------------------------------------------------------- its tag

void read_trial_spawner(nbt::Tag tag, TrialSpawner& s) {
    // TrialSpawnerStateData.Packed.MAP_CODEC: every field lenient - what is wrong in any way is its default
    if (!read_uuids(tag.get("registered_players"), s.detected)) s.detected.clear();
    if (!read_uuids(tag.get("current_mobs"), s.mobs)) s.mobs.clear();
    const auto a_long = [&](std::string_view name) {
        const nbt::Tag t = tag.get(name);
        return t.numeric() ? t.as_long() : i64{0};
    };
    s.cooldown_ends_at = a_long("cooldown_ends_at");
    s.next_mob_spawns_at = a_long("next_mob_spawns_at");
    s.total_spawned = int_in(tag, "total_mobs_spawned", 0, INT32_MAX, 0);
    bool whole = false;
    s.has_next = read_spawn_data(tag.get("spawn_data"), s.next, &whole) && whole;
    if (!s.has_next) s.next = {};
    s.ejecting = loot_table_key(tag.get("ejecting_loot_table"));
    // TrialSpawner.FullConfig.MAP_CODEC
    read_ref(tag.get("normal_config"), s.normal);
    read_ref(tag.get("ominous_config"), s.ominous);
    s.cooldown_length = int_in(tag, "target_cooldown_length", 0, INT32_MAX, TrialSpawner::kCooldownLength);
    s.player_range = int_in(tag, "required_player_range", 1, 128, TrialSpawner::kPlayerRange);
    s.no_dispensing = false;  // (what it dispenses stays, where it has rolled it: "if (dispensing != null) return dispensing")
}

void write_trial_spawner(const TrialSpawner& s, nbt::Writer& w) {
    if (!s.detected.empty()) put_uuids(w, "registered_players", s.detected);
    if (!s.mobs.empty()) put_uuids(w, "current_mobs", s.mobs);
    if (s.cooldown_ends_at != 0) w.put_long("cooldown_ends_at", s.cooldown_ends_at);
    if (s.next_mob_spawns_at != 0) w.put_long("next_mob_spawns_at", s.next_mob_spawns_at);
    if (s.total_spawned != 0) w.put_int("total_mobs_spawned", s.total_spawned);
    if (s.has_next) {
        w.begin_compound("spawn_data");
        write_spawn_data(s.next, w);
        w.end_compound();
    }
    if (!s.ejecting.empty()) w.put_string("ejecting_loot_table", s.ejecting);
    write_ref(s.normal, "normal_config", w);
    write_ref(s.ominous, "ominous_config", w);
    if (s.cooldown_length != TrialSpawner::kCooldownLength) w.put_int("target_cooldown_length", s.cooldown_length);
    if (s.player_range != TrialSpawner::kPlayerRange) w.put_int("required_player_range", s.player_range);
}

void write_trial_update(const TrialSpawner& s, bool active, nbt::Writer& w) {
    if (active) w.put_long("next_mob_spawns_at", s.next_mob_spawns_at);
    if (!s.has_next) return;
    w.begin_compound("spawn_data");
    write_spawn_data(s.next, w);
    w.end_compound();
}

// ---------------------------------------------------------------------------- its times

bool ready_to_open_shutter(i64 now, i64 cooldown_ends_at, i32 cooldown_length) {
    constexpr float kDelayBeforeOpen = 40.0f;  // DELAY_BEFORE_EJECT_AFTER_KILLING_LAST_MOB
    const i64 started = java_sub(cooldown_ends_at, static_cast<i64>(cooldown_length));
    return static_cast<float>(now) >= static_cast<float>(started) + kDelayBeforeOpen;
}
bool ready_to_eject(i64 now, i64 cooldown_ends_at, i32 cooldown_length) {
    constexpr float kBetweenEjections = 30.0f;  // TIME_BETWEEN_EACH_EJECTION
    const i64 started = java_sub(cooldown_ends_at, static_cast<i64>(cooldown_length));
    return std::fmod(static_cast<float>(java_sub(now, started)), kBetweenEjections) == 0.0f;
}
bool scans_now(i64 packed_pos, i64 now) { return java_add(packed_pos, now) % 20 == 0; }
i64 dispensing_seed(i64 world_seed, i32 x, i32 y, i32 z) {
    const auto low = [](i32 v, float by) { return proto::floor_int(static_cast<double>(static_cast<float>(v) / by)); };
    return java_add(world_seed, static_cast<i64>(proto::pack_block_pos(low(x, 30.0f), low(y, 20.0f), low(z, 30.0f))));
}

}  // namespace server
