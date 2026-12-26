// SPDX-License-Identifier: GPL-3.0-or-later
// A level for the tests of what a loot table asks (LootLevel), with somebody or something in it where a test puts it, and a
// source of random numbers that is a list.
#pragma once

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/snbt.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/packs/library.hpp"

// The level's random source, as a list: whole numbers (no more than the bound has), and floats; nought when it is used up.
struct Script {
    std::vector<i32> ints;
    std::vector<float> floats;
    usize i = 0, f = 0;
    server::loot::Draws draws() {
        return {this,
                [](void* p, i32 bound) {
                    Script& s = *static_cast<Script*>(p);
                    return s.i < s.ints.size() ? std::min(s.ints[s.i++], bound - 1) : 0;
                },
                [](void* p) {
                    Script& s = *static_cast<Script*>(p);
                    return s.f < s.floats.size() ? s.floats[s.f++] : 0.0f;
                }};
    }
};

// The loot of packs that touch all six registries and have said nothing yet: everything is the jar's still.
inline std::shared_ptr<server::packs::Loot> loot_of_packs() {
    auto all = std::make_shared<server::packs::Loot>();
    const auto fill = [](auto& of, server::LootRegistry which) {
        of.touched = true;
        server::each_loot_name(nullptr, which, [&](std::string_view id) { of.all.push_back({std::string(id), nullptr}); });
    };
    fill(all->tables, server::LootRegistry::kTable), fill(all->predicates, server::LootRegistry::kPredicate);
    fill(all->modifiers, server::LootRegistry::kModifier), fill(all->slot_sources, server::LootRegistry::kSlotSource);
    fill(all->ints, server::LootRegistry::kInt), fill(all->floats, server::LootRegistry::kFloat);
    return all;
}
// ...what one of them says of a name.
template <class T>
void put(server::packs::Loot::Registry<T>& of, const std::string& id, std::type_identity_t<std::shared_ptr<const T>> what) {
    const auto at =
        std::lower_bound(of.all.begin(), of.all.end(), id, [](const auto& e, const auto& name) { return e.id < name; });
    if (at != of.all.end() && at->id == id)
        at->what = std::move(what);
    else
        of.all.insert(at, {id, std::move(what)});
}

// SNBT as the bytes of its tag, in the network form.
inline std::vector<u8> tag_of(std::string_view snbt) {
    base::ByteBuf buf;
    nbt::SnbtError why;
    u32 at = 0;
    if (!nbt::read_snbt(snbt, at, buf, why)) return {};
    return {buf.data, buf.data + buf.len};
}

struct LootWorld : server::LootLevel {
    struct One {
        u32 type = 0;
        double at[3] = {0, 0, 0};
        Flags flags{};
        std::vector<server::EffectFacts> effects;
        std::map<u32, item::ItemStack> worn;  // by equipment slot
        i32 ticks = 0;
        u32 vehicle = kNobody, target = kNobody;
        std::vector<u32> passengers;
        std::string team, score_name;
        std::vector<std::string> tags;
        std::string tag;   // SNBT; "": it has none
        std::string name;  // a text as SNBT
        i32 cube = -1, raider = -1, sheared = -1;
        bool is_player = false;
        PlayerFacts player{};
        std::map<std::string, i32> advancements;  // "id" and "id|criterion"
    };
    std::map<u32, One> all;
    bool rain = false, thunder = false;
    i64 time = 0;
    std::map<std::string, i32> scores;            // "holder objective"
    std::map<std::string, std::string> storages;  // SNBT by its name
    std::map<i64, world::BlockState> blocks;      // by x
    std::string block_nbt;
    u32 biome_here = ~0u;
    i32 light_here = 0;
    std::shared_ptr<server::packs::Library> library;

    const server::packs::Library* packs() override { return library.get(); }
    bool raining() override { return rain; }
    bool thundering() override { return thunder; }
    i64 clock(u32) override { return time; }
    bool loaded(proto::BlockPos) override { return true; }
    world::BlockState state(proto::BlockPos p) override {
        const auto it = blocks.find(p.x);
        return it == blocks.end() ? world::kAir : it->second;
    }
    u32 biome(proto::BlockPos) override { return biome_here; }
    i32 light(proto::BlockPos) override { return light_here; }
    bool block_entity(proto::BlockPos) override { return !block_nbt.empty(); }
    static bool put(std::string_view snbt, base::ByteBuf& out) {
        const std::vector<u8> tag = tag_of(snbt);
        out.append(tag.data(), tag.size());
        return !tag.empty();
    }
    bool block_tag(proto::BlockPos, base::ByteBuf& out) override { return put(block_nbt, out); }

    const One* one(u32 who) const {
        const auto it = all.find(who);
        return it == all.end() ? nullptr : &it->second;
    }
    u32 type(u32 who) override { return one(who)->type; }
    void place(u32 who, double (&at)[3]) override { std::copy_n(one(who)->at, 3, at); }
    Flags flags(u32 who) override { return one(who)->flags; }
    void effects(u32 who, std::vector<server::EffectFacts>& out) override { out = one(who)->effects; }
    item::ItemStack worn(u32 who, u32 slot) override {
        const auto it = one(who)->worn.find(slot);
        return it == one(who)->worn.end() ? item::ItemStack() : it->second;
    }
    i32 ticks(u32 who) override { return one(who)->ticks; }
    u32 vehicle(u32 who) override { return one(who)->vehicle; }
    void passengers(u32 who, std::vector<u32>& out) override { out = one(who)->passengers; }
    u32 target(u32 who) override { return one(who)->target; }
    std::string team(u32 who) override { return one(who)->team; }
    const std::vector<std::string>* tags(u32 who) override { return &one(who)->tags; }
    bool entity_tag(u32 who, base::ByteBuf& out) override { return !one(who)->tag.empty() && put(one(who)->tag, out); }
    bool entity_name(u32 who, std::vector<u8>& text) override {
        text = one(who)->name.empty() ? std::vector<u8>() : tag_of(one(who)->name);
        return true;
    }
    std::string score_name(u32 who) override { return one(who)->score_name; }
    u32 of_damage(u32 slot) override { return one(slot) ? slot : kNobody; }
    i32 cube_size(u32 who) override { return one(who)->cube; }
    i32 raider(u32 who) override { return one(who)->raider; }
    i32 sheared(u32 who) override { return one(who)->sheared; }
    bool player(u32 who, PlayerFacts& f) override {
        f = one(who)->player;
        return one(who)->is_player;
    }
    i32 advancement(u32 who, std::string_view id, const std::string* criterion) override {
        const auto it = one(who)->advancements.find(std::string(id) + (criterion ? "|" + *criterion : ""));
        return it == one(who)->advancements.end() ? -1 : it->second;
    }
    bool score(std::string_view holder, std::string_view objective, i32& value) override {
        const auto it = scores.find(std::string(holder) + " " + std::string(objective));
        if (it == scores.end()) return false;
        value = it->second;
        return true;
    }
    bool storage(std::string_view id, const nbt::Path& path, base::ByteBuf& out) override {
        const auto it = storages.find(std::string(id));
        if (it == storages.end()) return false;
        const std::vector<u8> tag = tag_of(it->second);
        nbt::Doc doc;
        std::vector<nbt::Tag> found;
        std::string_view missing;
        if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        nbt::find(path, doc.root(), found, missing);
        nbt::Writer w(out);  // each wrapped, whatever it is
        w.root(nbt::kList);
        w.begin_list(nbt::kCompound, static_cast<u32>(found.size()));
        for (const nbt::Tag t : found) {
            w.entry(t.type, {});
            w.put_raw(t.bytes());
            w.end_compound();
        }
        return true;
    }
};
