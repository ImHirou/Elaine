// SPDX-License-Identifier: GPL-3.0-or-later
// What a data pack leaves in the world's files, and what of it is there once the pack is gone (docs/conventions/data-packs.md,
// "What a pack leaves behind"): a stack loses what it does not know and keeps the rest, a chunk has plains for the biome, and a
// number that was given stands for nothing else ever after.
#include <cstring>

#include "base/buf.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "proto/packets.hpp"
#include "server/items/loot.hpp"
#include "server/packs/own.hpp"
#include "server/packs/start.hpp"
#include "server/save/world_info.hpp"
#include "world/biomes.hpp"
#include "world/chunk_io.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ITEMS_HPP

using namespace pack_numbers;
using item::ItemStack;
using item::Verdict;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, proto::put_varint(buf, v)};
}
Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }
struct Value {
    u32 type;
    Bytes bytes;
};
using Values = std::vector<Value>;
// ItemStack.OPTIONAL_UNTRUSTED_STREAM_CODEC, which is how a stack stands in a file: count, item, and a patch whose values have
// their lengths.
Bytes stack(u32 item, const Values& values) {
    Bytes out = vi(1) + vi(item) + vi(static_cast<u32>(values.size())) + vi(0);
    for (const Value& v : values) out = out + vi(v.type) + vi(static_cast<u32>(v.bytes.size())) + v.bytes;
    return out;
}
// ...and one that lies in another, whose values have none.
Bytes inner(u32 item, const Values& values) {
    Bytes out = vi(item) + vi(1) + vi(static_cast<u32>(values.size())) + vi(0);
    for (const Value& v : values) out = out + vi(v.type) + v.bytes;
    return out;
}
// ItemEnchantments: how many, and (enchantment, level) of each.
Bytes levels(std::initializer_list<std::pair<u32, u32>> of) {
    Bytes out = vi(static_cast<u32>(of.size()));
    for (const auto& [enchantment, level] : of) out = out + vi(enchantment) + vi(level);
    return out;
}
// BannerPatternLayers: how many, and (pattern + 1, colour) of each.
Bytes layers(std::initializer_list<u32> patterns) {
    Bytes out = vi(static_cast<u32>(patterns.size()));
    for (const u32 p : patterns) out = out + vi(p + 1) + vi(3);
    return out;
}
Bytes name(std::string_view text) {  // a text component, as the string tag it is
    return Bytes{8, 0, static_cast<u8>(text.size())} + Bytes(text.begin(), text.end());
}

// What a file says, read and written again. "": it is refused.
struct Again {
    Verdict verdict;
    Bytes written;  // into a file
    Bytes sent;     // ...and what a client is sent of its patch
};
Again again(const Bytes& file) {
    proto::Reader r(file.data(), file.size());
    ItemStack s;
    Again out{item::read_kept(r, s, nullptr), {}, {}};
    if (out.verdict != Verdict::kOk) return out;
    EXPECT_TRUE(r.done());
    base::ByteBuf b;
    item::write_kept(b, s);
    out.written.assign(b.data, b.data + b.len);
    if (s.patch()) {
        const std::span<const u8> wire = item::patches().wire(s.patch());
        out.sent.assign(wire.begin(), wire.end());
    }
    return out;
}
Verdict from_a_client(const Bytes& sent) {
    proto::Reader r(sent.data(), sent.size());
    ItemStack s;
    return item::read_untrusted(r, s);
}

constexpr u32 kSharpness = reg::enchantment::kSharpness, kUnbreaking = reg::enchantment::kUnbreaking;
constexpr u32 kEnchantments = reg::enchantment::kCount, kPatterns = reg::banner_pattern::kCount,
              kMaterials = reg::trim_material::kCount, kInstruments = reg::instrument::kCount,
              kWolves = reg::wolf_variant::kCount, kBiomes = reg::worldgen_biome::kCount,
              kStructures = reg::worldgen_structure::kCount;
const Value kNamed{comp::kCustomName, name("mine")};

struct PackLeaves : PackNumbers {
    void SetUp() override {
        put("a",
            {"a/enchantment/first.json", "a/banner_pattern/first.json", "a/trim_material/first.json", "a/instrument/first.json",
             "a/wolf_variant/first.json", "a/worldgen/biome/first.json", "a/worldgen/structure/first.json"});
        put("b", {"b/enchantment/second.json", "b/banner_pattern/second.json", "b/worldgen/biome/second.json",
                  "b/worldgen/structure/second.json"});
        run_all({"a"});  // (which gives a's the lower numbers, for good)
    }
};

}  // namespace

// TagValueInput.read keeps what could be read ("error.partialValue()"): of the patch the components, of the enchantments and a
// banner's layers each by itself.
TEST_F(PackLeaves, AStackLosesWhatIsGoneAndKeepsTheRest) {
    const Bytes sword =
        stack(it::kDiamondSword,
              {{comp::kEnchantments, levels({{kSharpness, 3}, {kEnchantments, 2}, {kEnchantments + 1, 4}})}, kNamed});
    const Bytes banner = stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({5, kPatterns, kPatterns + 1, 6})}});
    const Bytes helmet = stack(it::kIronHelmet, {{comp::kTrim, vi(kMaterials + 1) + vi(1)}, kNamed});
    {
        const auto all = run_all({"a", "b"});
        for (const Bytes& s : {sword, banner, helmet}) {
            const Again same = again(s);
            ASSERT_EQ(same.verdict, Verdict::kOk);
            EXPECT_EQ(from_a_client(s), Verdict::kOk);
        }
    }
    {
        // What was behind a's has moved up, and is itself: in the file it keeps its number.
        const auto second = run_all({"b"});
        ASSERT_TRUE(reg::apart);
        Again s = again(sword);
        ASSERT_EQ(s.verdict, Verdict::kOk);
        EXPECT_EQ(s.sent, vi(2) + vi(0) + vi(comp::kCustomName) + kNamed.bytes + vi(comp::kEnchantments) +
                              levels({{kSharpness, 3}, {kEnchantments, 4}}));
        EXPECT_EQ(s.written,
                  stack(it::kDiamondSword, {kNamed, {comp::kEnchantments, levels({{kSharpness, 3}, {kEnchantments + 1, 4}})}}));
        EXPECT_EQ(again(s.written).written, s.written);
        s = again(banner);
        EXPECT_EQ(s.sent, vi(1) + vi(0) + vi(comp::kBannerPatterns) + layers({5, kPatterns, 6}));
        EXPECT_EQ(s.written, stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({5, kPatterns + 1, 6})}}));
        s = again(helmet);  // (a trim is its material and its pattern: without the one it is none)
        EXPECT_EQ(s.sent, vi(1) + vi(0) + vi(comp::kCustomName) + kNamed.bytes);
        // A client knows the numbers of this run and no others.
        EXPECT_EQ(from_a_client(stack(it::kDiamondSword, {{comp::kEnchantments, levels({{kEnchantments, 1}})}})), Verdict::kOk);
        EXPECT_EQ(from_a_client(sword), Verdict::kMalformed);
        EXPECT_EQ(from_a_client(banner), Verdict::kMalformed);
    }
    const auto none = run({});
    EXPECT_FALSE(reg::apart);  // (who is left has the number it has here)
    Again s = again(sword);
    EXPECT_EQ(s.written, stack(it::kDiamondSword, {kNamed, {comp::kEnchantments, levels({{kSharpness, 3}})}}));
    // One that had nothing else is as if it had never had any.
    s = again(stack(it::kDiamondSword, {{comp::kEnchantments, levels({{kEnchantments, 1}})}}));
    ASSERT_EQ(s.verdict, Verdict::kOk);
    EXPECT_EQ(s.written, stack(it::kDiamondSword, {}));
    // And so is what the world gave no number to, for its world.json may be older than the file: that costs an enchantment, and
    // no inventory. What is no number of any registry is no stack.
    for (const Value& v : Values{{comp::kEnchantments, levels({{kEnchantments + 2, 1}})},
                                 {comp::kInstrument, vi(kInstruments + 2)},
                                 {comp::kWolfVariant, vi(kWolves + 1)}})
        EXPECT_EQ(again(stack(it::kStick, {v, kNamed})).written, stack(it::kStick, {kNamed})) << v.type;
    EXPECT_EQ(again(stack(it::kStick, {{comp::kBannerPatterns, layers({4, kPatterns + 2})}})).written,
              stack(it::kStick, {{comp::kBannerPatterns, layers({4})}}));
    for (const Value& v : Values{{comp::kEnchantments, levels({{0x10000, 1}})},
                                 {comp::kBannerPatterns, layers({0x10000})},
                                 {comp::kInstrument, vi(0x10001)},
                                 {comp::kWolfVariant, vi(0x10000)}})
        EXPECT_EQ(again(stack(it::kStick, {v})).verdict, Verdict::kMalformed) << v.type;
}

namespace {

// What a saved tag holds, as a stack and as that stack's tag again. `typed`: as somebody types it, or a data pack says it.
std::string of_tag(const std::string& snbt, bool typed = false) {
    base::ByteBuf tag, back;
    nbt::SnbtError why;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, tag, why)) << snbt;
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    ItemStack s;
    if (item::stack_from_nbt(doc.root(), s, !typed) != Verdict::kOk) return "refused";
    nbt::Writer w(back);
    w.root(nbt::kCompound);
    item::stack_to_nbt(s, w);
    w.end_compound();
    EXPECT_EQ(doc.parse({back.data, back.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string out;
    nbt::print_snbt(doc.root(), out);
    return out;
}
// A stack's tag: one of an item with components, each as it is written. `within`: another's component - then a count of one is
// not said (ItemStackTemplate.CODEC).
std::string one(const std::string& item, const std::string& components, bool within = false) {
    return "{components:{" + components + "}," + (within ? "" : "count:1,") + "id:\"minecraft:" + item + "\"}";
}
std::string enchanted(const std::string& levels) { return "\"minecraft:enchantments\":{" + levels + "}"; }
constexpr const char *kSharp = "\"minecraft:sharpness\":5", *kWithFirst = "\"a:first\":1,\"minecraft:sharpness\":5";

// A stack in everything a stack may lie in, one in another: `sword` in a box, in a bundle, in a crossbow, on a pot, in a cube.
Strings boxed(const std::string& sword) {
    const std::string stones = "{count:64,id:\"minecraft:diamond\"}";
    const std::string holds = "\"minecraft:container\":[{item:" + stones + ",slot:0},{item:" + sword + ",slot:4}]";
    return {one("shulker_box", holds),
            one("bundle", "\"minecraft:bundle_contents\":[" + one("shulker_box", holds, true) + "," + sword + "," + stones + "]"),
            one("crossbow", "\"minecraft:charged_projectiles\":[" + sword + "]"),
            one("decorated_pot", "\"minecraft:pot_decorations\":{back:" + sword + ",front:" + stones + "}"),
            one("sulfur_cube_bucket", "\"minecraft:sulfur_cube_content\":" + sword)};
}

}  // namespace

// The other form a stack is kept in, by names - what a mob wears, a frame shows, a cart carries, an offer sells -, says the
// same: **what is gone takes nothing else with it**, at any depth. What somebody types is right or it is not.
TEST_F(PackLeaves, SoDoesWhatIsKeptByName) {
    const std::string bare = "{count:1,id:\"minecraft:diamond_sword\"}";
    const std::string had = one("diamond_sword", enchanted(kWithFirst)), has = one("diamond_sword", enchanted(kSharp));
    {
        const auto all = run_all({"a", "b"});
        EXPECT_EQ(of_tag(had), had);
        EXPECT_EQ(of_tag(had, true), had);
        for (const std::string& box : boxed(one("diamond_sword", enchanted(kWithFirst), true))) EXPECT_EQ(of_tag(box), box);
    }
    const auto none = run({});
    EXPECT_EQ(of_tag(had), has);
    EXPECT_EQ(of_tag(had, true), "refused");
    EXPECT_EQ(of_tag(one("diamond_sword", enchanted("\"a:first\":1"))), bare);
    EXPECT_EQ(of_tag(one("diamond_sword", enchanted("\"minecraft:smite\":256,\"minecraft:sharpness\":5"))), has);
    const Strings before = boxed(one("diamond_sword", enchanted(kWithFirst), true)),
                  after = boxed(one("diamond_sword", enchanted(kSharp), true));
    for (usize i = 0; i < before.size(); ++i) {
        EXPECT_EQ(of_tag(before[i]), after[i]);
        EXPECT_EQ(of_tag(before[i], true), "refused");
    }
    // A stack that is none is out of the list it was in, and the others are where they were.
    const std::string sword = "{id:\"minecraft:diamond_sword\"}";
    EXPECT_EQ(of_tag(one("shulker_box",
                         "\"minecraft:container\":[{item:{id:\"a:sword\"},slot:0},{item:" + sword + ",slot:4},{slot:5}]")),
              one("shulker_box", "\"minecraft:container\":[{item:" + sword + ",slot:4}]"));
    EXPECT_EQ(of_tag(one("bundle", "\"minecraft:bundle_contents\":[{id:\"a:sword\"}," + sword + "]")),
              one("bundle", "\"minecraft:bundle_contents\":[" + sword + "]"));
    EXPECT_EQ(of_tag(one("decorated_pot", "\"minecraft:pot_decorations\":{back:{id:\"a:sword\"},left:" + sword + "}")),
              one("decorated_pot", "\"minecraft:pot_decorations\":{left:" + sword + "}"));
    // Of a banner's layers and of a set of patterns each is by itself; what is one thing goes as one, and the stack keeps the
    // rest.
    EXPECT_EQ(of_tag(one("white_banner",
                         "\"minecraft:banner_patterns\":[{color:\"red\",pattern:\"a:first\"},"
                         "{color:\"blue\",pattern:\"minecraft:creeper\"}]")),
              one("white_banner", "\"minecraft:banner_patterns\":[{color:\"blue\",pattern:\"minecraft:creeper\"}]"));
    EXPECT_EQ(
        of_tag(one("stick", "\"minecraft:provides_banner_patterns\":[\"minecraft:bricks\",\"a:first\",\"minecraft:creeper\"]")),
        one("stick", "\"minecraft:provides_banner_patterns\":[\"minecraft:bricks\",\"minecraft:creeper\"]"));
    const std::string rare = "\"minecraft:rarity\":\"epic\"";
    for (const char* gone :
         {"\"minecraft:trim\":{material:\"a:first\",pattern:\"minecraft:coast\"}", "\"minecraft:instrument\":\"a:first\"",
          "\"minecraft:wolf/variant\":\"a:first\"", "\"minecraft:provides_banner_patterns\":\"#a:mine\"",
          "\"minecraft:provides_banner_patterns\":\"a:first\""})
        EXPECT_EQ(of_tag(one("stick", std::string(gone) + "," + rare)), one("stick", rare)) << gone;
}

// ...and of a set that a component has, a rule of a tool, what eating something does: each is by itself, and what need not be
// there is not there. (A tag is a name as well, and a pack's goes with it.)
// The same of what a file of ours says, which has its lists by their counts: one rule, one effect, one reduction is gone, and not
// the tool, the meal, the shield. What need not be there and names a tag that is gone is not there.
TEST_F(PackLeaves, AListInAComponentLosesWhatIsGoneAndKeepsTheRest) {
    const auto none = run({});
    const auto f32 = [](float v) {
        Bytes b(4);
        proto::put_f32(b.data(), v);
        return b;
    };
    const Bytes soft = vi(0) + str("a:soft"), stone = vi(2) + vi(1);
    const auto loses = [](u32 type, const Bytes& had, const Bytes& has) {
        const Again s = again(stack(it::kStick, {{type, had}, kNamed}));
        ASSERT_EQ(s.verdict, Verdict::kOk) << type;
        EXPECT_EQ(s.written, again(stack(it::kStick, {{type, has}, kNamed})).written) << type;
        EXPECT_EQ(again(stack(it::kStick, {{type, has}, kNamed})).written.size(), stack(it::kStick, {{type, has}, kNamed}).size())
            << type;
        EXPECT_EQ(again(s.written).written, s.written) << type;
    };
    const auto rule = [&](const Bytes& blocks, float speed) { return blocks + Bytes{1} + f32(speed) + Bytes{0}; };
    const Bytes tail = f32(1.0f) + vi(1) + Bytes{1};
    loses(comp::kTool, vi(3) + rule(soft, 5) + rule(stone, 2) + rule(soft, 7) + tail, vi(1) + rule(stone, 2) + tail);
    loses(comp::kTool, vi(1) + rule(soft, 5) + tail, vi(0) + tail);
    const Bytes meal = f32(1.6f) + vi(1) + Bytes{1} + vi(1) + Bytes{1},
                clears = vi(2);  // (a bool ahead of the sound: there is one)
    loses(comp::kConsumable, meal + vi(2) + (vi(1) + vi(0) + str("a:none")) + clears, meal + vi(1) + clears);
    loses(comp::kDeathProtection, vi(3) + clears + (vi(1) + vi(0) + str("a:none")) + clears, vi(2) + clears + clears);
    const auto shield = [&](const Bytes& of, const Bytes& by) {
        return f32(0) + f32(1) + vi(2) + (f32(90) + of + f32(0) + f32(1)) + (f32(45) + Bytes{0} + f32(1) + f32(0)) + f32(1) +
               f32(0) + f32(1) + by + Bytes{0, 0};
    };
    const Bytes gone = Bytes{1} + vi(0) + str("a:none");
    loses(comp::kBlocksAttacks, shield(gone, gone), shield({0}, {0}));
    const auto hat = [](const Bytes& who) { return vi(4) + Bytes{0, 0, 0} + who + Bytes{1, 1, 1, 0, 0, 0}; };  // (no sounds)
    loses(comp::kEquippable, hat(gone), hat({0}));
    const auto asks = [&](u32 n, const Bytes& components) {
        return vi(2) + Bytes{1} + stone + Bytes{0, 0} + vi(n) + components + vi(0) + Bytes{1} + stone + Bytes{0, 0} + vi(0) +
               vi(0);
    };
    // (A block predicate whose blocks are gone is one of any: vanilla's too, of a player's file and a chunk's -
    // tools/vanilla/gone_probe.py.)
    const Bytes any = Bytes{0, 0, 0} + vi(0) + vi(0), hard = Bytes{1} + stone + Bytes{0, 0} + vi(0) + vi(0);
    loses(comp::kCanBreak, vi(1) + (Bytes{1} + soft + Bytes{0, 0} + vi(0) + vi(0)), vi(1) + any);
    loses(comp::kCanPlaceOn, vi(2) + (Bytes{1} + soft + Bytes{0, 0} + vi(0) + vi(0)) + hard, vi(2) + any + hard);
    const Bytes damage = vi(comp::kDamage) + vi(3);
    loses(comp::kCanBreak, asks(2, vi(comp::kInstrument) + vi(kInstruments + 1) + damage), asks(1, damage));
}

TEST_F(PackLeaves, SoDoesWhatAComponentSaysOfSets) {
    const auto none = run({});
    const std::pair<std::string, std::string> all[] = {
        {"\"minecraft:tool\":{rules:[{blocks:\"#a:soft\",speed:5.0f},{blocks:\"minecraft:stone\",speed:2.0f}]}",
         "\"minecraft:tool\":{rules:[{blocks:\"minecraft:stone\",speed:2.0f}]}"},
        {"\"minecraft:equippable\":{allowed_entities:\"#a:mine\",slot:\"head\"}", "\"minecraft:equippable\":{slot:\"head\"}"},
        {"\"minecraft:damage_resistant\":{types:[\"a:first\",\"minecraft:fall\",\"minecraft:lava\"]}",
         "\"minecraft:damage_resistant\":{types:[\"minecraft:fall\",\"minecraft:lava\"]}"},
        {"\"minecraft:consumable\":{on_consume_effects:[{effects:\"#a:none\",type:\"minecraft:remove_effects\"},"
         "{type:\"minecraft:clear_all_effects\"}]}",
         "\"minecraft:consumable\":{on_consume_effects:[{type:\"minecraft:clear_all_effects\"}]}"},
        {"\"minecraft:can_break\":[{blocks:\"#a:soft\"},{blocks:\"minecraft:stone\"}]",
         "\"minecraft:can_break\":[{},{blocks:\"minecraft:stone\"}]"},
        {"\"minecraft:can_place_on\":{blocks:\"#a:soft\"}", "\"minecraft:can_place_on\":{}"},
    };
    for (const auto& [had, has] : all) {
        EXPECT_EQ(of_tag(one("stick", had)), one("stick", has));
        EXPECT_EQ(of_tag(one("stick", had), true), "refused");
        EXPECT_EQ(of_tag(one("stick", has), true), one("stick", has));
    }
}

// A pack that is there with a mistake in it takes nothing from anybody: what its entry is on keeps it, in both forms, until the
// file is right - and nobody can have it anew.
TEST_F(PackLeaves, WhatIsWrongIsKept) {
    Resources all = laid({"a", "b"});
    for (const char* path : {"enchantment", "banner_pattern", "trim_material", "instrument", "wolf_variant"})
        ASSERT_TRUE(all.leave_out("a", std::string(path) + "/first.json")) << path;
    Run made;
    ASSERT_TRUE(make_numbers(&all, kept, nullptr, made.rows, err)) << err;
    made.tables.apply(made.rows.patches());
    ASSERT_FALSE(reg::enchantment::has(kEnchantments));
    for (const Bytes& s : {stack(it::kDiamondSword, {{comp::kEnchantments, levels({{kSharpness, 3}, {kEnchantments, 2}})}}),
                           stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({5, kPatterns, 6})}}),
                           stack(it::kIronHelmet, {{comp::kTrim, vi(kMaterials + 1) + vi(1)}}),
                           stack(it::kStick, {{comp::kInstrument, vi(kInstruments + 1)}}),
                           stack(it::kStick, {{comp::kWolfVariant, vi(kWolves)}})}) {
        EXPECT_EQ(again(s).written, s);
        EXPECT_EQ(from_a_client(s), Verdict::kOk);  // (who has it in his hand may put it down)
    }
    const std::string had = one("diamond_sword", enchanted(kWithFirst));
    EXPECT_EQ(of_tag(had), had);
    for (const std::string& box : boxed(one("diamond_sword", enchanted(kWithFirst), true))) EXPECT_EQ(of_tag(box), box);
    EXPECT_EQ(of_tag(had, true), "refused");
}

// A client is told of what a filter has taken, for the numbers behind it stay: a creative player's own list of enchanted books
// has it. The book comes without it, and nobody is thrown out for the click.
TEST_F(PackLeaves, AClientMayNameWhatAFilterTook) {
    put("f", {"x/enchantment/a.json"}, "^enchantment/sharpness|^banner_pattern/creeper|^instrument/ponder_goat_horn");
    const auto with = run({"f"});
    const auto sent = [](const Bytes& bytes) {
        proto::Reader r(bytes.data(), bytes.size());
        ItemStack s;
        EXPECT_EQ(item::read_untrusted(r, s), Verdict::kOk);
        base::ByteBuf b;
        item::write_untrusted(b, s);
        return Bytes(b.data, b.data + b.len);
    };
    EXPECT_EQ(sent(stack(it::kEnchantedBook, {{comp::kStoredEnchantments, levels({{kSharpness, 5}, {kUnbreaking, 3}})}})),
              stack(it::kEnchantedBook, {{comp::kStoredEnchantments, levels({{kUnbreaking, 3}})}}));
    EXPECT_EQ(sent(stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({reg::banner_pattern::kCreeper, 6})}})),
              stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({6})}}));
    EXPECT_EQ(sent(stack(it::kStick, {{comp::kInstrument, vi(reg::instrument::kPonderGoatHorn + 1)}, kNamed})),
              stack(it::kStick, {kNamed}));
    // One that the program itself has put on a stack - it knows them as constants - is written as it is, and gone the next time.
    // (The numbers in a file are others than here for a's sake.)
    ASSERT_TRUE(reg::apart);
    item::PatchId id = 0;
    item::PatchBuilder patch;
    const Bytes both = levels({{kSharpness, 5}, {kUnbreaking, 3}});
    patch.set(comp::kEnchantments, both);
    ASSERT_EQ(patch.build(id), Verdict::kOk);
    base::ByteBuf b;
    item::write_kept(b, ItemStack(it::kDiamondSword, 1, id));
    EXPECT_EQ(Bytes(b.data, b.data + b.len), stack(it::kDiamondSword, {{comp::kEnchantments, both}}));
}

// A stack may have every enchantment there is, and packs add as many as they like: whoever goes over them has room for all.
TEST_F(PackLeaves, AStackMayHaveMoreEnchantmentsThanTheJarHas) {
    Strings files;
    for (u32 i = 0; i < 100; ++i) files.push_back("x/enchantment/n" + std::to_string(100 + i) + ".json");
    put("many", files);
    const auto with = run({"many"});
    ASSERT_EQ(reg::enchantment::count(), kEnchantments + 100);
    ItemStack s(it::kDiamondSword, 1);
    for (u32 e = 0; e < reg::enchantment::count(); ++e) server::loot::set_enchantment(s, e, 2, false);
    for (u32 e = 0; e < reg::enchantment::count(); ++e) ASSERT_EQ(s.enchantment_level(e), 2) << e;
    server::loot::set_enchantment(s, kEnchantments + 50, 0, false);
    EXPECT_EQ(s.enchantment_level(kEnchantments + 50), 0);
    EXPECT_EQ(s.enchantment_level(kEnchantments + 99), 2);
}

TEST_F(PackLeaves, WhatIsOneThingIsGoneAsOne) {
    const auto none = run({});
    const Values gone{
        {comp::kInstrument, vi(kInstruments + 1)},
        {comp::kWolfVariant, vi(kWolves)},
        {comp::kProvidesTrimMaterial, vi(kMaterials + 1)},
        {comp::kTrim, vi(kMaterials + 1) + vi(1)},
        // A tag that a pack had, and a text with a stack in it that has the pack's enchantment: these are named where they stand.
        {comp::kProvidesBannerPatterns, vi(0) + str("a:mine")},
        {comp::kProvidesBannerPatterns, vi(2) + vi(kPatterns)},  // (a set of one is that one)
    };
    for (const Value& v : gone) {
        const Again s = again(stack(it::kStick, {v, kNamed}));
        ASSERT_EQ(s.verdict, Verdict::kOk) << v.type;
        EXPECT_EQ(s.written, stack(it::kStick, {kNamed})) << v.type;
    }
    // Of a list of patterns those are left that are there.
    const Again some = again(stack(it::kStick, {{comp::kProvidesBannerPatterns, vi(4) + vi(3) + vi(kPatterns) + vi(9)}}));
    EXPECT_EQ(some.written, stack(it::kStick, {{comp::kProvidesBannerPatterns, vi(3) + vi(3) + vi(9)}}));
}

// A stack in a stack has its components without a length each: what is gone is read to its end, and the next one is found.
TEST_F(PackLeaves, SoDoesAStackInAStack) {
    const Values had{
        {comp::kInstrument, vi(kInstruments + 1)}, kNamed, {comp::kEnchantments, levels({{kEnchantments, 1}, {kUnbreaking, 2}})}};
    const Bytes bundle = inner(it::kStick, had) + inner(it::kStone, {});
    const Bytes box = stack(it::kShulkerBox,
                            {{comp::kContainer, vi(2) + Bytes{1} + inner(it::kBundle, {{comp::kBundleContents, vi(2) + bundle}}) +
                                                    Bytes{1} + inner(it::kStick, had)}});
    {
        const auto all = run_all({"a", "b"});
        ASSERT_EQ(again(box).verdict, Verdict::kOk);
    }
    const auto none = run({});
    const Again s = again(box);
    ASSERT_EQ(s.verdict, Verdict::kOk);
    const Bytes stick = inner(it::kStick, {kNamed, {comp::kEnchantments, levels({{kUnbreaking, 2}})}});
    EXPECT_EQ(s.written,
              stack(it::kShulkerBox,
                    {{comp::kContainer, vi(2) + Bytes{1} +
                                            inner(it::kBundle, {{comp::kBundleContents, vi(2) + stick + inner(it::kStone, {})}}) +
                                            Bytes{1} + stick}}));
}

// ---------------------------------------------------------------------------- chunks

namespace {

constexpr world::Layout kLayout{-64, -4, 24, true};

// A chunk of stone and nothing, as a file has it.
Bytes chunk_bytes(world::Chunk& c) {
    base::ByteBuf out;
    world::encode_chunk(c, {}, out);
    return {out.data, out.data + out.len};
}
struct ReadChunk {
    world::LoadedChunk made;
    std::string err;
    bool ok;
    explicit ReadChunk(const Bytes& bytes) {
        world::EmptyGenerator gen(63, reg::worldgen_biome::kPlains);
        ok = world::load_chunk(bytes, 3, -7, kLayout, gen, made, err);
    }
    const world::Chunk& chunk() const { return made.chunk; }
};

}  // namespace

// PalettedContainerFactory: the default of a biome that is none is plains, for each entry of a section's palette by itself.
TEST_F(PackLeaves, AChunkHasPlainsWhereABiomeIsGone) {
    constexpr u16 kPlains = reg::worldgen_biome::kPlains, kDesert = reg::worldgen_biome::kDesert;
    Bytes file;
    {
        const auto all = run_all({"a", "b"});
        world::Chunk c;
        c.x = 3, c.z = -7, c.sections_count = 24, c.light_count = 26;
        for (u32 si = 0; si < 24; ++si) c.biome[si] = kPlains;
        c.biome[0] = kBiomes, c.biome[1] = kBiomes + 1;
        world::BiomeSection several[world::kMaxSections];
        world::ChunkArena arena;
        const auto section = [&](u32 si, std::initializer_list<u16> by_turns) {
            std::vector<u16> ids(world::kSectionVolume);
            for (u32 i = 0; i < ids.size(); ++i) ids[i] = by_turns.begin()[i % by_turns.size()];
            several[si] = world::pack_biomes(ids.data(), c.biome[si], [&](usize bytes) { return arena.alloc(bytes); });
        };
        section(2, {kBiomes, kDesert, kPlains, kBiomes + 1});
        section(3, {kBiomes, kPlains});
        c.biomes = several;
        world::StructureBox boxes[] = {
            {7, 0, 0xf0, 0xf0, 0, 5}, {kStructures, 1, 0xf0, 0xf0, 0, 9}, {kStructures + 1, 0, 0x10, 0x10, 3, 4}};
        c.structure_boxes = {sizeof boxes, reinterpret_cast<u8*>(boxes)}, c.boxes_known = true;
        file = chunk_bytes(c);
        const ReadChunk same(file);
        ASSERT_TRUE(same.ok) << same.err;
        EXPECT_FALSE(same.chunk().dirty);
        EXPECT_EQ(same.chunk().biome[1], kBiomes + 1);
        EXPECT_EQ(world::boxes_of(same.chunk()).size(), 3u);
    }
    {
        const auto second = run_all({"b"});
        const ReadChunk r(file);
        ASSERT_TRUE(r.ok) << r.err;
        const world::Chunk& c = r.chunk();
        EXPECT_TRUE(c.dirty);  // (so that it is forgotten there as well)
        EXPECT_EQ(c.biome[0], kPlains);
        EXPECT_EQ(c.biome[1], kBiomes);   // b's, which has moved up
        EXPECT_EQ(c.biomes[2].count, 3);  // (each once: what was a's and what was plains are one)
        for (u32 i = 0; i < world::kSectionVolume; ++i)
            ASSERT_EQ(c.biome_at(2, i), (std::array<u16, 4>{kPlains, kDesert, kPlains, kBiomes})[i % 4]) << i;
        EXPECT_EQ(c.biomes[3].bits, 0);
        EXPECT_EQ(c.biome[3], kPlains);
        const auto boxes = world::boxes_of(c);
        ASSERT_EQ(boxes.size(), 2u);
        EXPECT_EQ(boxes[0].structure(), 7u);
        EXPECT_EQ(boxes[1], (world::StructureBox{kStructures, 0, 0x10, 0x10, 3, 4}));
        // Written, b's have the numbers they were given.
        const Bytes written = chunk_bytes(const_cast<world::Chunk&>(c));
        const auto all = run_all({"a", "b"});  // (upon the other: what is asked here is what stands in the file)
        const ReadChunk back(written);
        ASSERT_TRUE(back.ok) << back.err;
        EXPECT_FALSE(back.chunk().dirty);
        EXPECT_EQ(back.chunk().biome[0], kPlains);  // a is there again, and what was its is not
        EXPECT_EQ(back.chunk().biome[1], kBiomes + 1);
        EXPECT_EQ(world::boxes_of(back.chunk())[1].structure(), kStructures + 1);
    }
    // A number that the world gave to nothing - its world.json is older than the chunk - is plains as well: a chunk is worth more
    // than a biome of it.
    const auto none = run({});
    Bytes newer = file;
    const Bytes low{static_cast<u8>(kBiomes), 0, 0}, high{static_cast<u8>(kBiomes + 2), 0, 0};
    const auto at = std::search(newer.begin(), newer.end(), low.begin(), low.end());
    ASSERT_NE(at, newer.end());
    std::copy(high.begin(), high.end(), at);
    const ReadChunk r(newer);
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_EQ(r.chunk().biome[0], kPlains);
    EXPECT_TRUE(r.chunk().dirty);
}

// A structure's box has fifteen bits for which one it is, and a file from before it had more than eight reads as it did.
TEST_F(PackLeaves, AStructureHasANumberBeyondAByte) {
    std::vector<std::string> many;
    for (u32 i = 0; i < 400; ++i) many.push_back("m/worldgen/structure/n" + std::to_string(i) + ".json");
    put("many", many);
    constexpr u32 kFar = kStructures + 350;
    const std::vector<world::StructureBox> boxes{
        {7, true, 0xf0, 0x21, -5, 5}, {kFar, false, 0xf0, 0xf0, 0, 9}, {kFar, true, 0xf0, 0xf0, 0, 9}};
    const u8* const bytes = reinterpret_cast<const u8*>(boxes.data());
    const Bytes as_ever{7, 1, 0xf0, 0x21, 0xfb, 0xff, 5, 0};
    EXPECT_EQ(Bytes(bytes, bytes + 8), as_ever);
    EXPECT_EQ(boxes[1].structure(), kFar);
    EXPECT_FALSE(boxes[1].whole());
    EXPECT_EQ(boxes[2].structure(), kFar);
    EXPECT_TRUE(boxes[2].whole());
    const auto held = [](const ReadChunk& r) {
        const auto of = world::boxes_of(r.chunk());
        return std::vector<world::StructureBox>(of.begin(), of.end());
    };
    Bytes file;
    {
        const auto all = run_all({"a", "b", "many"});
        ASSERT_TRUE(reg::worldgen_structure::has(kFar));
        world::Chunk c;
        c.x = 3, c.z = -7, c.sections_count = 24, c.light_count = 26;
        std::vector<world::StructureBox> its = boxes;
        c.structure_boxes = {static_cast<u32>(its.size() * sizeof its[0]), reinterpret_cast<u8*>(its.data())},
        c.boxes_known = true;
        file = chunk_bytes(c);
        const ReadChunk same(file);
        ASSERT_TRUE(same.ok) << same.err;
        EXPECT_EQ(held(same), boxes);
    }
    {
        // The first is gone: each of the others is one less here, and has the number it was given in the file.
        const auto rest = run_all({"b", "many"});
        const ReadChunk r(file);
        ASSERT_TRUE(r.ok) << r.err;
        ASSERT_EQ(held(r).size(), 3u);
        EXPECT_EQ(held(r)[1].structure(), kFar - 1);
        const Bytes written = chunk_bytes(const_cast<world::Chunk&>(r.chunk()));
        const auto all = run_all({"a", "b", "many"});
        const ReadChunk back(written);
        ASSERT_TRUE(back.ok) << back.err;
        EXPECT_EQ(held(back), boxes);
    }
    const auto none = run({});
    const ReadChunk r(file);
    ASSERT_TRUE(r.ok) << r.err;
    EXPECT_EQ(held(r), std::vector<world::StructureBox>{boxes[0]});
}

// A structure's number in a chunk is its place among worldgen's rows and in the registry: one and the same.
TEST(Registries, StructuresAndBiomesAreNumberedAsTheJarsFiles) {
    const OwnPack jar;
    const auto& structures = jar.kinds()[jar.kind_of("worldgen/structure")].names;
    ASSERT_EQ(structures.size(), worldgen::structure_count());
    for (u32 i = 0; i < structures.size(); ++i) EXPECT_EQ(structures[i], worldgen::structure_name(i));
    // And of what a client is told the jar's order is that of its files. (Not of the dimensions, which no file of the jar's
    // says.)
    for (const reg::Registry& r : std::span(reg::registries, reg::kRegistries)) {
        const u32 kind = jar.kind_of(r.key.substr(10));
        if (!r.names || kind == OwnPack::kNone) continue;
        const auto& names = jar.kinds()[kind].names;
        ASSERT_EQ(names.size(), r.jar) << r.key;
        for (u32 i = 0; i < r.jar; ++i) EXPECT_EQ(names[i], r.names[i]) << r.key;
    }
}

// ---------------------------------------------------------------------------- world.json

// What the numbers mean is written down with the world, and read ahead of it; with a mistake in that no file of the world's can
// be read, and the server does not start.
TEST_F(PackLeaves, TheWorldKeepsWhatEachNumberIs) {
    run_all({"a", "b"});
    ASSERT_EQ(kept.of.size(), 7u);  // (of the registries of which a file has numbers)
    const std::string path = dir.path + "/world.json";
    server::Settings s;
    s.level_name = dir.path;
    const auto opened = [&](server::WorldInfo& world) {
        err.clear();
        return find_packs(s, world, err) && read_packs(world, nullptr, err);
    };
    {
        server::WorldInfo world;
        world.kept.numbers = kept;
        std::ofstream(path) << server::world_json(world, {}, world.kept);
    }
    {
        server::WorldInfo world;
        ASSERT_TRUE(opened(world)) << err;
        EXPECT_EQ(world.kept.numbers, kept);
        EXPECT_FALSE(world.once.numbered);
        // No pack is on, and what they left is known to be gone.
        EXPECT_EQ(reg::enchantment::count(), kEnchantments);
        EXPECT_EQ(reg::registries[reg::enchantment::kRegistry].kept, kEnchantments + 2);
        const std::string json = server::world_json(world, {}, world.kept);
        EXPECT_NE(json.find("\"b:second\""), std::string::npos);
        EXPECT_NE(json.find("\"format\": 2,"), std::string::npos)
            << json;  // (which a server that knows of no numbers does not open)
    }
    EXPECT_EQ(reg::registries[reg::enchantment::kRegistry].kept, kEnchantments);  // (the program is itself again)
    {
        server::WorldInfo world;  // (a world that never had a pack says nothing of it, and is what it was)
        const std::string json = server::world_json(world, {}, world.kept);
        EXPECT_EQ(json.find("registries"), std::string::npos);
        EXPECT_NE(json.find("\"format\": 1,"), std::string::npos) << json;
    }
    {
        std::ofstream(path) << "{\"format\":2,\"data_packs\":{\"enabled\":[],\"disabled\":[]}}";
        server::WorldInfo world;  // (somebody has taken them out of it)
        EXPECT_FALSE(opened(world));
        EXPECT_NE(err.find("registries"), std::string::npos) << err;
    }
    for (const char* text : {"[]", "{\"minecraft:enchantment\":[]}", "{\"minecraft:enchantment\":{\"names\":[]}}",
                             "{\"minecraft:enchantment\":{\"jar\":43}}", "{\"minecraft:enchantment\":{\"jar\":43,\"names\":[1]}}",
                             "{\"minecraft:enchantment\":{\"jar\":43,\"names\":[\"a:a\",\"a:a\"]}}",
                             "{\"minecraft:enchantment\":{\"jar\":-1,\"names\":[\"a:a\"]}}",
                             // Another version's: its numbers are not ours.
                             "{\"minecraft:enchantment\":{\"jar\":42,\"names\":[\"a:a\"]}}"}) {
        std::ofstream(path) << "{\"data_packs\":{\"enabled\":[],\"disabled\":[]},\"registries\":" << text << "}";
        server::WorldInfo world;
        EXPECT_FALSE(opened(world)) << text;
        EXPECT_NE(err.find("registries") != std::string::npos ? 0u : err.find("enchantment"), std::string::npos) << err;
    }
}
