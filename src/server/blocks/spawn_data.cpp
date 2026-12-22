// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/blocks/spawn_data.hpp"

#include <algorithm>
#include <bit>

#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "server/mobs/equipment.hpp"
#include "world/block.hpp"

namespace server {

namespace {

// InclusiveRange.INT (ExtraCodecs.intervalCodec): a number, a list of two, or {min_inclusive, max_inclusive} - and
// then the least may be no more than the most. False: none of these.
bool read_range(nbt::Tag t, i32& lo, i32& hi) {
    if (t.numeric()) {
        lo = hi = t.as_int();
        return true;
    }
    if (t.collection()) {
        if (t.size() != 2) return false;
        i32 v[2];
        u32 n = 0;
        for (const nbt::Tag e : t.elements()) {
            if (!e.numeric()) return false;
            v[n++] = e.as_int();
        }
        lo = v[0], hi = v[1];
    } else if (t.type == nbt::kCompound) {
        const nbt::Tag a = t.get("min_inclusive"), b = t.get("max_inclusive");
        if (!a.numeric() || !b.numeric()) return false;
        lo = a.as_int(), hi = b.as_int();
    } else {
        return false;
    }
    return lo <= hi;
}

// ...and written: one number where both ends are the same, else the two as a list (NbtOps makes an int array of it).
void write_range(nbt::Writer& w, std::string_view name, i32 lo, i32 hi) {
    if (lo == hi) {
        w.put_int(name, lo);
    } else {
        const i32 both[2] = {lo, hi};
        w.put_int_array(name, both);
    }
}

// CustomSpawnRules.CODEC. False: none.
bool read_rules(nbt::Tag rules, SpawnData& d) {
    if (rules.type != nbt::kCompound) return false;
    // lightLimit: lenientOptionalFieldOf (what does not read is nought to fifteen), validated against 0..15
    const auto limit = [&](std::string_view name, i32& lo, i32& hi) {
        i32 a = 0, b = 15;
        if (const nbt::Tag v = rules.get(name); v && read_range(v, a, b)) lo = a, hi = b;
        return lo >= 0 && hi <= 15;
    };
    if (limit("block_light_limit", d.block_min, d.block_max) && limit("sky_light_limit", d.sky_min, d.sky_max))
        return d.custom = true;
    d.block_min = d.sky_min = 0, d.block_max = d.sky_max = 15;
    return false;
}

// EquipmentTable.CODEC, whose DROP_CHANCES_CODEC is a chance for every slot or a map of slots to theirs. False: none.
bool read_equipment(nbt::Tag t, EquipmentTable& out, bool& whole) {
    if (t.type != nbt::kCompound || (out.loot_table = loot_table_key(t.get("loot_table"))).empty()) return false;
    const nbt::Tag chances = t.get("slot_drop_chances");
    if (chances.numeric()) {
        out.named = 0xFF;
        std::fill(std::begin(out.chance), std::end(out.chance), chances.as_float());
    } else if (chances.type == nbt::kCompound) {
        for (const nbt::Tag e : chances.entries()) {
            const auto* const slot =
                std::find(std::begin(equipment::kSlotNames), std::end(equipment::kSlotNames), nbt::to_utf8(e.name()));
            if (slot == std::end(equipment::kSlotNames) || !e.numeric()) {
                whole = false;
                continue;
            }
            const usize i = static_cast<usize>(slot - equipment::kSlotNames);
            out.named |= static_cast<u8>(1u << i), out.chance[i] = e.as_float();
        }
    } else if (chances) {
        whole = false;
    }
    return true;
}

void write_equipment(const EquipmentTable& e, nbt::Writer& w) {
    w.put_string("loot_table", e.loot_table);
    if (e.named == 0) return;
    const bool same = e.named == 0xFF && std::all_of(std::begin(e.chance), std::end(e.chance), [&](float c) {
                          return std::bit_cast<u32>(c) == std::bit_cast<u32>(e.chance[0]);
                      });
    if (same) return w.put_float("slot_drop_chances", e.chance[0]);
    w.begin_compound("slot_drop_chances");
    for (u32 i = 0; i < item::equip::kCount; ++i)
        if (e.named >> i & 1) w.put_float(equipment::kSlotNames[i], e.chance[i]);
    w.end_compound();
}

}  // namespace

std::string loot_table_key(nbt::Tag t) {
    proto::Identifier id;
    if (t.type != nbt::kString || !proto::parse_identifier(t.str(), id)) return {};
    return std::string(id.ns) + ":" + std::string(id.path);
}

void set_spawned_entity(SpawnData& d, nbt::Tag entity) {
    d.entity.clear();
    d.type = ~0u;
    const std::string id = loot_table_key(entity.get("id"));  // (Identifier.CODEC, whatever it is a name of)
    d.has_id = !id.empty();
    base::ByteBuf out;
    nbt::Writer w(out);
    bool put = false;
    for (const nbt::Tag e : entity.entries()) {
        if (e.name() == "id") {
            if (d.has_id && !put) w.put_string("id", id), put = true;  // (where it was: CompoundTag keeps its place)
            continue;
        }
        w.put_raw(e.name(), e.type, e.bytes());
    }
    w.end_compound();
    d.entity.assign(out.data, out.data + out.len);
    if (!d.has_id) return;
    if (const u32 type = world::find_entity_type(id); type != world::kNoId) d.type = type;
}

bool read_spawn_data(nbt::Tag t, SpawnData& out, bool* whole) {
    if (t.type != nbt::kCompound) return false;
    const nbt::Tag entity = t.get("entity");
    if (entity.type != nbt::kCompound) return false;
    SpawnData d;
    bool all = true;
    if (const nbt::Tag rules = t.get("custom_spawn_rules")) all = read_rules(rules, d);
    if (const nbt::Tag equipment = t.get("equipment")) {
        d.dressed = read_equipment(equipment, d.equipment, all);
        all = all && d.dressed;
    }
    set_spawned_entity(d, entity);
    out = std::move(d);
    if (whole) *whole = all;
    return true;
}

void write_spawn_data(const SpawnData& d, nbt::Writer& w) {
    w.put_raw("entity", nbt::kCompound, d.entity);
    if (d.custom) {
        w.begin_compound("custom_spawn_rules");
        if (d.block_min != 0 || d.block_max != 15) write_range(w, "block_light_limit", d.block_min, d.block_max);
        if (d.sky_min != 0 || d.sky_max != 15) write_range(w, "sky_light_limit", d.sky_min, d.sky_max);
        w.end_compound();
    }
    if (d.dressed) {
        w.begin_compound("equipment");
        write_equipment(d.equipment, w);
        w.end_compound();
    }
}

bool parse_spawned_entity(const SpawnData& d, base::ByteBuf& bytes, nbt::Doc& doc) {
    bytes.clear();
    *bytes.reserve(1) = nbt::kCompound;  // (the type, then the payload: a nameless tag)
    ++bytes.len;
    bytes.append(d.entity.data(), d.entity.size());
    return doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
}

bool read_spawns(nbt::Tag list, std::vector<WeightedSpawn>& out) {
    out.clear();
    if (!list.collection()) return false;
    u64 total = 0;
    for (const nbt::Tag e : list.elements()) {
        WeightedSpawn s;
        if (e.type != nbt::kCompound || !read_spawn_data(e.get("data"), s.data) || !takes_weight(e.get("weight"), total))
            continue;
        s.weight = e.get("weight").as_int();
        out.push_back(std::move(s));
    }
    return true;
}

void write_spawns(nbt::Writer& w, std::string_view name, const std::vector<WeightedSpawn>& spawns) {
    w.begin_list(name, nbt::kCompound, static_cast<u32>(spawns.size()));
    for (const WeightedSpawn& s : spawns) {
        w.begin_compound();
        w.begin_compound("data");
        write_spawn_data(s.data, w);
        w.end_compound();
        w.put_int("weight", s.weight);
        w.end_compound();
    }
}

}  // namespace server
