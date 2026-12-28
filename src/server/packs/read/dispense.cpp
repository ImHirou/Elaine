// SPDX-License-Identifier: GPL-3.0-or-later
// What dispensers do: `dispense_behavior/*.json` (DispenseBehavior.LIST_CODEC), a list of behaviours that are tried one after
// another. (A stack may have a list of its own, which is a tag: item/dispense_behavior.hpp reads that, by the same rules.)
#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "item/dispense_behavior.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/float_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_DISPENSE_HPP

namespace server::packs {

namespace gd = proto::gen::dispense;

namespace {

gd::Drawn drawn(const FloatProvider& f) { return {static_cast<u8>(f.kind), {f.v[0], f.v[1], f.v[2], f.v[3]}}; }

// Vec3.CODEC: a list of three numbers
void read_offset(Record& in, double (&out)[3]) {
    const std::vector<Record::Both> all = in.elements("offset");
    if (!in.good()) return;
    if (all.size() != 3 || !std::ranges::all_of(all, [](const Record::Both& v) { return Record::is_number(v.json); }))
        return void(in.no("Input is not a list of 3 elements: offset"));
    for (u32 i = 0; i < 3; ++i) out[i] = yyjson_get_num(all[i].json);
}

bool read_behavior(Record& in, WrittenSounds& sounds, gd::Behavior& out) {
    const std::string type = in.id("type");
    if (!in.good()) return false;
    u32 kind = 0;
    while (kind < item::kDispenseTypes && item::dispense_type_name(static_cast<item::Dispense>(kind)) != type) ++kind;
    if (kind == item::kDispenseTypes) return in.no("Unknown registry key in minecraft:dispense_behavior_type: " + type);
    out = {};
    out.type = static_cast<u8>(kind), out.sound = gd::kNoSound;
    switch (static_cast<item::Dispense>(kind)) {
        case item::Dispense::kShootProjectile:
            read_offset(in, out.offset);
            out.scale = in.real("scale");
            out.uncertainty = in.number("uncertainty", 0.0f, 128.0f), out.power = in.number("power", 0.0f, 128.0f);
            in.within_if_there("sound", [&](Record& its) {
                out.sound = sounds.of(its, "sound");
                out.volume = drawn(read_float_provider(its, "volume")), out.pitch = drawn(read_float_provider(its, "pitch"));
            });
            break;
        case item::Dispense::kTransformBlock:
            out.transformer = static_cast<u16>(in.entry("transformer", "block_transformer"));
            break;
        default: break;
    }
    return in.good();
}

}  // namespace

void read_dispense(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "dispense_behavior";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& entries = r.numbers.of(kFolder);
    WrittenSounds& sounds = sounds_of(out);
    // (Of one whose file is wrong nothing comes: a list of nothing, which clicks.)
    std::vector<gd::List> lists = r.rows<gd::List>(kFolder, gd::jar::kLists, {0, 0});
    std::vector<gd::Behavior> rows(std::begin(gd::jar::kBehaviors), std::end(gd::jar::kBehaviors));
    r.each(kFolder, [&](const Element& e, std::string& why) {
        if (!yyjson_is_arr(e.json)) return why = "Not a json array", false;
        const usize many = yyjson_arr_size(e.json), first = rows.size();
        if (e.said)
            nbt::Writer(*e.said).root(nbt::kList), nbt::Writer(*e.said).begin_list(nbt::kCompound, static_cast<u32>(many));
        std::vector<nbt::Tag> tags;
        for (const nbt::Tag t : e.tag.elements()) tags.push_back(t);
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(e.json, i, n, one) {
            Record in(r, one, i < tags.size() ? tags[i] : nbt::Tag{}, why, e.said);
            if (!r.files.may().keep(sizeof(gd::Behavior)) || !in.good() || !read_behavior(in, sounds, rows.emplace_back()))
                return rows.resize(first), false;
        }
        if (rows.size() > UINT16_MAX) return rows.resize(first), why = "There are more behaviours than there is room for", false;
        lists[entries.find(e.id)] = {static_cast<u16>(first), static_cast<u16>(many)};
        return true;
    });
    out.rows.take(gd::kLists, std::move(lists));
    out.rows.take(gd::kBehaviors, std::move(rows));
}

}  // namespace server::packs
