// SPDX-License-Identifier: GPL-3.0-or-later
// Benchmarks of what blocks do: recipes, furnaces, an entity against the blocks.
#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "bench.hpp"
#include "item/components.hpp"
#include "item/recipe_tables.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "proto/frame.hpp"
#include "proto/wire.hpp"
#include "server/blocks/block_entity.hpp"
#include "server/game_events.hpp"
#include "server/packs/environment.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_ITEMS_HPP

namespace benchmark {

namespace it = proto::gen::item;
using item::ItemStack;

namespace {

// What is made of what: by the program's own recipes, and once more by the same as a world has them whose data packs say
// something of recipes (item/recipe_tables.hpp), which is one load more for each table that is asked. `by`: which of the two.
void recipe_benchmarks(const std::string& by) {
    const auto bench = [&](const char* name, double per, const char* unit, auto&& f) {
        benchmark::bench((name + by).c_str(), per, unit, f);
    };
    {
        // A crafting grid is matched on every change of it: a click. The chest is the long
        // case - planks are named by more recipes than anything else - and nine of them in a
        // 3x3 grid match nothing, which walks the whole list.
        ItemStack chest[9], full[9], sticks[9], odd[9];
        for (u32 i = 0; i < 9; ++i) {
            if (i != 4) chest[i] = ItemStack(it::kOakPlanks, 1);
            full[i] = ItemStack(it::kOakPlanks, 1);
        }
        sticks[1] = sticks[4] = ItemStack(it::kOakPlanks, 1);
        odd[0] = ItemStack(it::kIronIngot, 1);
        odd[8] = ItemStack(it::kFlint, 1);
        bench("craft: a chest (8 planks, shaped)", 1, "M/s", [&] { g_sink = item::craft(chest, 3, 3).item(); });
        bench("craft: sticks (2 planks)", 1, "M/s", [&] { g_sink = item::craft(sticks, 3, 3).item(); });
        bench("craft: flint and steel (shapeless)", 1, "M/s", [&] { g_sink = item::craft(odd, 3, 3).item(); });
        bench("craft: 9 planks, no recipe", 1, "M/s", [&] { g_sink = item::craft(full, 3, 3).item(); });
        bench("smelting: the recipe of an item", 1, "M/s", [&] { g_sink = item::smelting(it::kIronOre).result; });
    }
    {
        // A brewing stand asks with every tick whether its reagent makes something of a bottle: here of the third.
        item::PatchBuilder patch(0);
        static constexpr u8 kWater[] = {1, 0, 0, 0, 0};
        patch.set(proto::gen::component::kPotionContents, kWater);
        item::PatchId water = 0;
        patch.build(water);
        const ItemStack bottle(it::kPotion, 1, water), wart(it::kNetherWart, 1), glass(it::kGlassBottle, 1);
        bench("brewing: what a reagent makes of three bottles", 1, "M/s", [&] {
            u16 last = 0;
            item::Brewer brewer(wart, last);
            g_sink = brewer.makes(glass) || brewer.makes(glass) || brewer.makes(bottle);
        });
        // ...which it remembers while the four are what they were: of one that brews, and of one whose reagent makes nothing.
        server::Chest brews, idle;
        for (u32 slot = 0; slot < 3; ++slot) brews.items[slot] = slot < 2 ? glass : bottle, idle.items[slot] = bottle;
        brews.items[3] = wart, idle.items[3] = ItemStack(it::kRedstone, 1);
        bench("brewing: a stand's tick, it goes on", 1, "M/s", [&] { g_sink = server::brewable_now(brews); });
        bench("brewing: a stand's tick, its reagent makes nothing", 1, "M/s", [&] { g_sink = server::brewable_now(idle); });
    }
    {
        // Furnaces tick every tick, all of them. Idle ones - nearly all, in a world that has
        // thousands - cost the test at the top of the loop; burning ones the whole serverTick.
        std::vector<server::Furnace> idle(10000), burning(10000);
        for (server::Furnace& f : idle) f.alive = true;
        const auto refill = [&] {
            for (server::Furnace& f : burning) {
                f = {};
                f.alive = true;
                f.set_item(server::Furnace::kInput, ItemStack(it::kCobblestone, 64));
                f.set_item(server::Furnace::kFuel, ItemStack(it::kCoal, 64));
            }
        };
        refill();
        u32 ticks = 0;
        bench("furnace: tick 10 000 idle", 1e3, "K ticks/s", [&] {
            u32 lit = 0;
            for (server::Furnace& f : idle)
                if (!f.idle()) lit += f.tick().lit;
            g_sink = lit;
        });
        bench("furnace: tick 10 000 burning", 1e3, "K ticks/s", [&] {
            if (++ticks % 12000 == 0) refill();  // before the 64 stones are through
            u32 lit = 0;
            for (server::Furnace& f : burning)
                if (!f.idle()) lit += f.tick().lit;
            g_sink = lit;
        });
    }
}

// As many recipes of a pack as may name one item (server/packs/read/recipes.cpp, kMostByItem), and as many as there may be of
// all: a full grid of nine things that all of them name, and that none of them takes, for the last of the nine is another's.
void crowded_benchmarks(u32 rows, const char* name) {
    namespace rc = proto::gen::recipe;
    static constexpr u16 kItems[] = {it::kDirt, it::kSand,  it::kStone, it::kStick, it::kClay,
                                     it::kBone, it::kApple, it::kBrick, it::kFlint};
    std::vector<u32> first{0};
    std::vector<u16> items;
    for (const u16 item : kItems) items.push_back(item), first.push_back(static_cast<u32>(items.size()));
    rc::Crafting c{};
    c.kind = rc::kShapeless, c.a = 9, c.result = it::kDiamond, c.count = 1;
    for (u32 k = 0; k < 9; ++k) c.ing[k] = static_cast<u16>(k < 8 ? k : 0);  // (the dirt twice, and no flint)
    const std::vector<rc::Crafting> all(rows, c);
    item::Recipes packs = item::Recipes::the_jars();
    packs.crafting = all, packs.ingredient_first = first, packs.ingredient_items = items;
    packs.cooking = {}, packs.stonecutting = {}, packs.smithing = {}, packs.brewing = {}, packs.all = {};
    const item::RecipeIndex index(packs);
    packs.index = &index;
    item::use_recipes(&packs);
    ItemStack full[9];
    for (u32 k = 0; k < 9; ++k) full[k] = ItemStack(kItems[k == 8 ? 7 : k], 1);
    bench(name, 1e-3, "K/s", [&] { g_sink = item::craft(full, 3, 3).item(); });
    item::use_recipes(nullptr);
}

}  // namespace

// A tool whose rules are a stack's own (item/tool.cpp): asked by who digs with it, and gone through first - as every one of 65 in
// turn is, for no more are kept - with a rule, and with as many as a client may send.
void tool_benchmarks() {
    const auto tools = [](u32 rules, u32 n) {
        std::vector<ItemStack> all;
        for (u32 i = 0; i < n; ++i) {
            constexpr std::string_view kTag = "minecraft:blocks_motion";
            std::vector<u8> b(16 + rules * (kTag.size() + 8));
            u8* p = proto::put_varint(b.data(), rules);
            for (u32 r = 0; r < rules; ++r) {
                *p++ = 0, *p++ = static_cast<u8>(kTag.size());
                p = std::copy(kTag.begin(), kTag.end(), p);
                *p++ = 1, p = proto::put_f32(p, r == rules / 2 ? static_cast<float>(i + 1) : 3.0f), *p++ = 0;
            }
            p = proto::put_f32(p, 1.0f), *p++ = 1, *p++ = 1;
            item::PatchBuilder patch(0);
            patch.set(proto::gen::component::kTool, {b.data(), p});
            item::PatchId id = 0;
            if (patch.build(id) == item::Verdict::kOk) all.emplace_back(it::kDiamondPickaxe, 1, id);
        }
        return all;
    };
    const u32 stone = world::find_block("minecraft:stone");
    for (const auto& [name, rules, n] : {std::tuple{"tool: a stack's own, asked again", 2113u, 1u},
                                         {"tool: a rule gone through", 1u, 65u},
                                         {"tool: 64 KB of rules gone through", 2113u, 65u}}) {
        const std::vector<ItemStack> all = tools(rules, n);
        u32 next = 0;
        bench(name, 1, "M/s", [&] { g_sink = static_cast<u32>(item::mining_speed(all[next = (next + 1) % n], stone)); });
    }
}

void game_benchmarks() {
    recipe_benchmarks("");
    tool_benchmarks();
    crowded_benchmarks(2048, "craft: 2048 recipes that name what lies there");
    crowded_benchmarks(65534, "craft: 65 534 recipes that name what lies there");
    {
        item::Recipes packs = item::Recipes::the_jars();
        const item::RecipeIndex index(packs);
        const item::RecipeNames names(packs);
        packs.index = &index, packs.names = &names;
        item::use_recipes(&packs);
        recipe_benchmarks(", with data packs");
        item::use_recipes(nullptr);
    }
    {
        // What moving one entity costs: a box the size of a primed TNT against a flat world -
        // falling onto the ground (it is stopped), and the line of sight an explosion asks for.
        world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
        world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
        dim.ticking(0, 0);
        world::CollideScratch scratch;
        const world::Aabb resting{{8.01, -60.0, 8.01}, {8.99, -59.02, 8.99}}, flying{{8.01, -50.0, 8.01}, {8.99, -49.02, 8.99}};
        const double fall[3] = {0.01, -0.04, 0.01};
        double out[3];
        bench("collide: a TNT resting on the ground", 1, "M/s", [&] {
            world::collide(dim, resting, fall, 0.0f, false, out, scratch);
            g_sink = static_cast<u64>(out[1] * 1e9);
        });
        bench("collide: a TNT in the air", 1, "M/s", [&] {
            world::collide(dim, flying, fall, 0.0f, false, out, scratch);
            g_sink = static_cast<u64>(out[1] * -1e9);
        });
        // The rays of one TNT lying on the ground - and the same asking the world for the block
        // at every point of every ray, which is how it was first written.
        float strengths[world::kBlastRays];
        for (u32 i = 0; i < world::kBlastRays; ++i) strengths[i] = static_cast<float>(i * 2654435761u >> 8) / 16777216.0f;
        world::BlastScratch blast;
        std::vector<world::BlockAt> reached;
        bench("blast: the rays of a TNT on the ground", 1e3, "K/s", [&] {
            world::blast_positions(dim, 8.5, -59.93875, 8.5, 4.0f, strengths, blast, reached);
            g_sink = reached.size();
        });
        bench("blast: the same, a world lookup per point", 1e3, "K/s", [&] {
            u32 ray = 0, hits = 0;
            for (i32 xx = 0; xx < 16; ++xx) {
                for (i32 yy = 0; yy < 16; ++yy) {
                    for (i32 zz = 0; zz < 16; ++zz) {
                        if (xx != 0 && xx != 15 && yy != 0 && yy != 15 && zz != 0 && zz != 15) continue;
                        double xd = static_cast<double>(static_cast<float>(xx) / 15.0f * 2.0f - 1.0f);
                        double yd = static_cast<double>(static_cast<float>(yy) / 15.0f * 2.0f - 1.0f);
                        double zd = static_cast<double>(static_cast<float>(zz) / 15.0f * 2.0f - 1.0f);
                        const double d = std::sqrt(xd * xd + yd * yd + zd * zd);
                        xd /= d, yd /= d, zd /= d;
                        float power = 4.0f * (0.7f + strengths[ray++] * 0.6f);
                        double xp = 8.5, yp = -59.93875, zp = 8.5;
                        for (; power > 0; power -= 0.22500001f) {
                            const world::BlockState s =
                                dim.block(proto::floor_int(xp), proto::floor_int(yp), proto::floor_int(zp));
                            if (!world::is_air(s)) power -= (world::block_info_of(s).explosion_resistance + 0.3f) * 0.3f;
                            hits += power > 0;
                            xp += xd * 0.30000001192092896, yp += yd * 0.30000001192092896, zp += zd * 0.30000001192092896;
                        }
                    }
                }
            }
            g_sink = hits;
        });
        const double from[3] = {8.5, -59.9, 8.5}, to[3] = {14.3, -58.2, 11.7}, under[3] = {12.5, -62.5, 9.5};
        bench("clip: 7 blocks of open air", 1, "M/s", [&] { g_sink = world::clip_hits(dim, from, to); });
        bench("clip: into the ground", 1, "M/s", [&] { g_sink = world::clip_hits(dim, from, under); });
    }
    {
        // What a step, a hit, a block that is set asks of whoever listens (Game::game_event, post_game_event): nobody in the
        // dimension; a thousand sensors, all of them far away; fifty in the chunks about, each of them too far; and a cube of
        // 22 a side of them about the place - each free to hear, and each busy with what it heard before.
        using server::Listeners;
        const auto step = [](Listeners& l, i32 x, i32 y, i32 z) -> u32 {
            if (!l.any() || l.count(Listeners::kSensors) == 0) return 0;
            u32 near = 0;
            l.sections(Listeners::kSensors, x, y, z, 16, [&](Listeners::Section& s, const i32(&at)[3]) {
                for (u32 i = 0; i < s.n; i += Listeners::kLanes)
                    near += static_cast<u32>(std::popcount(Listeners::near(s, i, at)));
                return true;
            });
            return near;
        };
        Listeners none, far, about, field, busy;
        for (u32 i = 0; i < 1000; ++i) {
            const i32 x = 256 + static_cast<i32>(i % 32) * 8, z = 256 + static_cast<i32>(i / 32) * 8;
            far.add(Listeners::kSensors, i, x, 64, z, 8, 64);
        }
        for (u32 i = 0; i < 50; ++i)
            about.add(Listeners::kSensors, i, static_cast<i32>(i % 10) * 4 - 16, 90, static_cast<i32>(i / 10) * 8 - 16, 8, 64);
        for (u32 i = 0; i < 22 * 22 * 22; ++i) {
            const i32 x = static_cast<i32>(i % 22) + 21, y = static_cast<i32>(i / 22 % 22) + 53,
                      z = static_cast<i32>(i / 484) + 21;
            field.add(Listeners::kSensors, i, x, y, z, 8, 64);
            busy.add(Listeners::kSensors, i, x, y, z, 8, -1);
        }
        i32 at = 0;
        const auto thousand = [&](Listeners& l) {
            u32 found = 0;
            for (i32 i = 0; i < 1000; ++i) {
                asm volatile("" : : "r"(&l) : "memory");  // (each asks anew whether anybody listens, as each step of a game does)
                found += step(l, (at + i) & 63, 64, (i * 7) & 63);
            }
            at = (at + 1) & 63;
            g_sink = found;
        };
        bench("game event: nobody listens", 1e3, "M/s", [&] { thousand(none); });
        bench("game event: 1000 sensors, all far away", 1e3, "M/s", [&] { thousand(far); });
        bench("game event: 50 sensors about, out of reach", 1e3, "M/s", [&] { thousand(about); });
        bench("game event: in a cube of 10 648 sensors", 1e3, "M/s", [&] { thousand(field); });
        bench("game event: in a cube of 10 648 that are busy", 1e3, "M/s", [&] { thousand(busy); });
    }
    {
        // An attribute of a place in the general way (server/packs/environment.hpp), which a game goes by with a data pack that
        // has a say: what a tick works out once, and what each who asks behind that in the same tick pays.
        namespace attribute = proto::gen::environment::attribute;
        server::Clock clocks[server::kMostClocks];
        const float rain = 0.5f, thunder = 0.25f;
        server::packs::Surroundings here(server::packs::environment_of_the_jar(), proto::gen::reg::dimension_type::kOverworld,
                                         {clocks, &rain, &thunder});
        bench("environment: the sky's light, a tick each", 1, "M/s", [&] {
            ++clocks[0].total_ticks, here.next_tick();
            g_sink = static_cast<u64>(here.number(attribute::kGameplaySkyLightLevel));
        });
        bench("environment: do monsters burn, 1000 in a tick", 1e3, "M/s", [&] {
            ++clocks[0].total_ticks, here.next_tick();
            u32 burn = 0;
            for (u32 i = 0; i < 1000; ++i) burn += here.flag(attribute::kGameplayMonstersBurn);
            g_sink = burn;
        });
        bench("environment: do golems melt, in 1000 biomes", 1e3, "M/s", [&] {
            u32 melt = 0;
            for (u32 i = 0; i < 1000; ++i) melt += here.flag(attribute::kGameplaySnowGolemMelts, i % 67);
            g_sink = melt;
        });
    }
}

}  // namespace benchmark
