// SPDX-License-Identifier: GPL-3.0-or-later
// Advancements: the tables held to the pack's own words, the packets field by field, which advancements a client is shown, and a
// player's progress against a model that keeps it in the plainest way there is. What the pack says - names, requirements,
// rewards, icons - is written out here by hand from its JSON, and the layouts from the STREAM_CODECs of the 26.3 jar; the order
// of a HashSet was taken from Java's own.
#include "server/records/advancements.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "../nbt_bytes.hpp"
#include "item/components.hpp"
#include "nbt/nbt.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "server/commands/command.hpp"
#include "text/text.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_ITEMS_HPP

namespace {

using namespace server;
using namespace nbt_bytes;
namespace component = proto::gen::component;
namespace items = proto::gen::item;
namespace pattern = proto::gen::reg::banner_pattern;

u32 named(std::string_view id) {
    const u32 a = advancement::find(id);
    EXPECT_NE(a, advancement::kNone) << id;
    return a;
}
u32 criterion(std::string_view id, std::string_view name) {
    const u32 c = advancement::criterion(named(id), name);
    EXPECT_NE(c, advancement::kNone) << id << " " << name;
    return c;
}

// ---- an advancement as update_advancements carries it (PositionedAdvancement.STREAM_CODEC), read by the layout alone

struct Sent {
    std::string id, parent;
    bool has_parent = false, shown = false, telemetry = false;
    u32 item = 0, frame = 0, flags = 0;
    std::string background;
    std::vector<std::vector<std::string>> requirements;
    float x = 0, y = 0;
};
void skip_tag(proto::Reader& r) {
    nbt::Doc doc;
    ASSERT_EQ(doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    r.bytes(doc.size());
}
Sent read_sent(proto::Reader& r) {
    Sent a;
    a.id = r.str(999);
    a.has_parent = r.boolean();
    if (a.has_parent) a.parent = r.str(999);
    a.shown = r.boolean();
    if (a.shown) {  // DisplayInfo.serializeToNetwork
        skip_tag(r);
        skip_tag(r);
        a.item = r.varint();
        EXPECT_EQ(r.varint(), 1u) << a.id;  // (every icon is one of its item)
        const u32 set = r.varint();
        EXPECT_EQ(r.varint(), 0u) << a.id;
        for (u32 i = 0; i < set; ++i) {
            const u32 type = r.varint();
            EXPECT_EQ(item::skip_value(type, r), item::Verdict::kOk) << a.id << ", component " << type;
        }
        a.frame = r.varint();
        a.flags = r.be32();
        if (a.flags & 1) a.background = r.str(999);
    }
    a.requirements.resize(r.varint());
    for (auto& any_of : a.requirements) {
        any_of.resize(r.varint());
        for (std::string& name : any_of) name = r.str(999);
    }
    a.telemetry = r.boolean();
    a.x = r.f32();
    a.y = r.f32();
    return a;
}
const std::vector<Sent>& all_sent() {
    static const std::vector<Sent> kAll = [] {
        std::vector<Sent> out;
        for (u32 a = 0; a < advancement::kCount; ++a) {
            const std::span<const u8> bytes = advancement::wire(a);
            proto::Reader r(bytes.data(), bytes.size());
            out.push_back(read_sent(r));
            EXPECT_TRUE(r.done()) << out.back().id;
        }
        return out;
    }();
    return kAll;
}

// ---- the plainest model of PlayerAdvancements: AdvancementProgress as a set of names, everything else worked out anew

struct Model {
    std::set<u32> met;
    bool done(u32 a) const {
        const auto& requirements = all_sent()[a].requirements;
        return !requirements.empty() && std::all_of(requirements.begin(), requirements.end(), [&](const auto& any_of) {
            return std::any_of(any_of.begin(), any_of.end(),
                               [&](const std::string& name) { return met.contains(advancement::criterion(a, name)); });
        });
    }
};

// AdvancementVisibilityEvaluator, as it stands there: a stack of what each on the way down says, and a node after all below it.
struct Evaluator {
    enum Rule { kShow, kHide, kNoChange };
    std::map<u32, std::vector<u32>> children;
    std::function<bool(u32)> shown, hidden, done;
    std::vector<Rule> ascendants;
    std::set<u32> visible;
    bool evaluate(u32 node) {
        const bool self = done(node);
        ascendants.push_back(!shown(node) ? kHide : self ? kShow : hidden(node) ? kHide : kNoChange);
        bool any = self;
        for (const u32 child : children[node]) any |= evaluate(child);
        bool is = any;
        for (u32 i = 0; !is && i <= 2; ++i) {
            const Rule rule = ascendants[ascendants.size() - 1 - i];
            if (rule == kHide) break;
            is = rule == kShow;
        }
        ascendants.pop_back();
        if (is) visible.insert(node);
        return any;
    }
    std::set<u32> run(u32 root) {
        ascendants.assign(3, kNoChange);
        visible.clear();
        evaluate(root);
        return visible;
    }
};
std::set<u32> visible_to(const Model& m) {
    static const auto kChildren = [] {
        std::map<u32, std::vector<u32>> out;
        for (u32 a = 0; a < advancement::kCount; ++a) out[advancement::parent(a)].push_back(a);
        return out;
    }();
    Evaluator e;
    e.children = kChildren;
    e.shown = [](u32 a) { return all_sent()[a].shown; };
    e.hidden = [](u32 a) { return (all_sent()[a].flags & 4) != 0; };
    e.done = [&](u32 a) { return m.done(a); };
    std::set<u32> out;
    for (const u32 root : kChildren.at(advancement::kNone)) out.merge(e.run(root));
    return out;
}

// What a client has of it when it has taken every packet (ClientAdvancements.update).
struct Client {
    std::set<u32> has;
    std::map<u32, std::map<u32, i64>> progress;  // advancement -> criterion -> when, of those that are met
    void take(const Advancements::News& news, const Advancements& of) {
        if (news.reset) has.clear(), progress.clear();
        for (const u16 a : news.added) EXPECT_TRUE(has.insert(a).second) << advancement::id(a) << " is there already";
        for (const u16 a : news.removed) EXPECT_EQ(has.erase(a), 1u) << advancement::id(a) << " is not there";
        for (const u16 a : news.progress) {
            EXPECT_TRUE(has.contains(a)) << "progress of " << advancement::id(a) << ", which it does not have";
            std::map<u32, i64>& mine = progress[a];
            mine.clear();
            const advancement::Range r = advancement::criteria(a);
            for (u32 c = r.first; c < r.first + r.count; ++c)
                if (of.met(c)) mine[c] = of.met_at(c);
        }
    }
};

// java.util.HashMap, as far as the order of what is in it goes (a HashSet is one): buckets by the hash, each a list in the order
// it was put there, and twice as many buckets as soon as more than three quarters of them are in it - resize splits each list,
// and leaves the order of both. clear() leaves the buckets.
class JavaSet {
  public:
    // HashMap.hash over Identifier.hashCode: 31 * namespace + path, of String.hashCode.
    static u32 hash(u16 a) {
        const auto of = [](std::string_view s) {
            u32 h = 0;
            for (const char c : s) h = 31 * h + static_cast<u8>(c);
            return h;
        };
        const u32 h = 31 * of("minecraft") + of(advancement::id(a).substr(10));
        return h ^ h >> 16;
    }
    void add(u16 a) {
        std::vector<u16>& mine = buckets_[hash(a) & (buckets_.size() - 1)];
        if (std::find(mine.begin(), mine.end(), a) != mine.end()) return;
        mine.push_back(a);
        if (4 * ++size_ <= 3 * buckets_.size()) return;
        std::vector<std::vector<u16>> twice(2 * buckets_.size());
        for (const u16 x : all()) twice[hash(x) & (twice.size() - 1)].push_back(x);
        buckets_ = std::move(twice);
    }
    void clear() {
        for (std::vector<u16>& bucket : buckets_) bucket.clear();
        size_ = 0;
    }
    std::vector<u16> all() const {
        std::vector<u16> out;
        for (const std::vector<u16>& bucket : buckets_) out.insert(out.end(), bucket.begin(), bucket.end());
        return out;
    }

  private:
    std::vector<std::vector<u16>> buckets_ = std::vector<std::vector<u16>>(16);
    usize size_ = 0;
};

// Of the progress in a packet, that of what is done, in its order: of nothing else does anything slide in.
std::vector<std::string_view> done_in(const std::vector<u16>& progress, const Advancements& of) {
    std::vector<std::string_view> out;
    for (const u16 a : progress)
        if (of.done(a)) out.push_back(advancement::id(a).substr(10));
    return out;
}

// Its triggers' bits, from who listens.
u64 triggers_of(const Advancements& a) {
    u64 out = 0;
    for (u32 c = 0; c < advancement::kCriteria; ++c)
        if (a.listening(c)) out |= 1ull << advancement::trigger_of(c);
    return out;
}

Bytes utf(std::string_view s) { return Bytes{static_cast<u8>(s.size())} + raw(s); }  // STRING_UTF8, of less than 128 bytes
Bytes f32(float v) { return be32(std::bit_cast<u32>(v)); }
Bytes translated(std::string_view key) { return root(10, compound({s("translate", key)})); }
Bytes id16(u32 v) { return {static_cast<u8>(v | 0x80), static_cast<u8>(v >> 7)}; }  // a VarInt of two bytes

Bytes wire(std::string_view id) {
    const std::span<const u8> bytes = advancement::wire(named(id));
    return {bytes.begin(), bytes.end()};
}

}  // namespace

// ---------------------------------------------------------------------------- the tables

TEST(Advancements, TheTablesSayWhatThePackSays) {
    struct Criterion {
        std::string_view name;
        trigger::Trigger trigger;
    };
    const struct {
        std::string_view id, parent;
        std::vector<Criterion> criteria;  // in the order of its file
        i32 experience;
        bool gives_a_recipe;
    } kSaid[] = {
        {"minecraft:story/root", "", {{"crafting_table", trigger::kInventoryChanged}}, 0, false},
        {"minecraft:story/enter_the_nether",
         "minecraft:story/form_obsidian",
         {{"entered_nether", trigger::kChangedDimension}},
         0,
         false},
        {"minecraft:adventure/salvage_sherd",
         "minecraft:adventure/root",
         {{"desert_pyramid", trigger::kPlayerGeneratesContainerLoot},
          {"desert_well", trigger::kPlayerGeneratesContainerLoot},
          {"has_sherd", trigger::kInventoryChanged},
          {"ocean_ruin_cold", trigger::kPlayerGeneratesContainerLoot},
          {"ocean_ruin_warm", trigger::kPlayerGeneratesContainerLoot},
          {"trail_ruins_common", trigger::kPlayerGeneratesContainerLoot},
          {"trail_ruins_rare", trigger::kPlayerGeneratesContainerLoot}},
         0,
         false},
        {"minecraft:nether/all_effects",
         "minecraft:nether/all_potions",
         {{"all_effects", trigger::kEffectsChanged}},
         1000,
         false},
        {"minecraft:adventure/arbalistic", "minecraft:adventure/ol_betsy", {{"arbalistic", trigger::kKilledByArrow}}, 85, false},
        {"minecraft:recipes/building_blocks/oak_planks",
         "minecraft:recipes/root",
         {{"has_logs", trigger::kInventoryChanged}, {"has_the_recipe", trigger::kRecipeUnlocked}},
         0,
         true},
        {"minecraft:recipes/root", "", {{"impossible", trigger::kImpossible}}, 0, false},
    };
    for (const auto& said : kSaid) {
        const u32 a = named(said.id);
        EXPECT_EQ(advancement::id(a), said.id);
        EXPECT_EQ(advancement::parent(a), said.parent.empty() ? advancement::kNone : named(said.parent)) << said.id;
        const advancement::Range r = advancement::criteria(a);
        ASSERT_EQ(r.count, said.criteria.size()) << said.id;
        for (u32 i = 0; i < r.count; ++i) {
            EXPECT_EQ(advancement::criterion_name(r.first + i), said.criteria[i].name);
            EXPECT_EQ(advancement::trigger_of(r.first + i), said.criteria[i].trigger) << said.criteria[i].name;
            EXPECT_EQ(advancement::of(r.first + i), a);
            EXPECT_EQ(advancement::criterion(a, said.criteria[i].name), r.first + i);
        }
        EXPECT_EQ(advancement::reward(a).experience, said.experience) << said.id;
        EXPECT_EQ(advancement::reward(a).recipe != advancement::kNone, said.gives_a_recipe) << said.id;
    }
    EXPECT_NE(advancement::reward(named("recipes/building_blocks/oak_planks")).recipe,
              advancement::reward(named("recipes/building_blocks/birch_planks")).recipe);
    EXPECT_EQ(advancement::criterion(named("story/root"), "crafting_tabl"), advancement::kNone);
    EXPECT_EQ(advancement::criterion(named("story/root"), ""), advancement::kNone);
}

TEST(Advancements, AnIdFindsItsOwnAndNoOther) {
    const u32 root = named("minecraft:story/root");
    EXPECT_EQ(advancement::find("story/root"), root);
    EXPECT_EQ(advancement::find(":story/root"), root);
    for (const std::string_view none :
         {"", "minecraft:", "minecraft:story", "minecraft:story/", "minecraft:story/roo", "story/rootx", "other:story/root",
          "minecraf:story/root", "minecraft:Story/Root", "a:b:c", "minecraft:~"})
        EXPECT_EQ(advancement::find(none), advancement::kNone) << none;
    // All of them, by id, each once.
    const std::span<const u16> all = advancement::all();
    ASSERT_EQ(all.size(), advancement::kCount);
    for (usize i = 0; i < all.size(); ++i) {
        EXPECT_EQ(advancement::find(advancement::id(all[i])), all[i]);
        if (i > 0) {
            EXPECT_LT(advancement::id(all[i - 1]), advancement::id(all[i]));
        }
    }
    // Those that have a display come first (tools/mcgen/advancement_data.py).
    for (u32 a = 0; a < advancement::kCount; ++a)
        EXPECT_EQ(all_sent()[a].shown, a < advancement::gen::kShown) << advancement::id(a);
}

// AdvancementCommands.addChildren: a child, then all that is below it, then the next - of the story, by hand from the parents in
// its files.
TEST(Advancements, WhoStandsBelowIsBehindItsParent) {
    std::vector<std::string> below;
    for (const u16 a : advancement::below(named("story/root"))) below.emplace_back(advancement::id(a).substr(16));
    EXPECT_EQ(below,
              (std::vector<std::string>{"mine_stone", "upgrade_tools", "smelt_iron", "iron_tools", "mine_diamond", "enchant_item",
                                        "shiny_gear", "lava_bucket", "form_obsidian", "enter_the_nether", "cure_zombie_villager",
                                        "follow_ender_eye", "enter_the_end", "obtain_armor", "deflect_arrow"}));
    EXPECT_TRUE(advancement::below(named("story/enter_the_end")).empty());
    usize trees = 0;
    for (u32 a = 0; a < advancement::kCount; ++a) {
        for (const u16 b : advancement::below(a)) {
            u32 up = b;
            while (up != advancement::kNone && up != a) up = advancement::parent(up);
            EXPECT_EQ(up, a) << advancement::id(b) << " is not below " << advancement::id(a);
        }
        if (advancement::parent(a) == advancement::kNone) trees += 1 + advancement::below(a).size();
    }
    EXPECT_EQ(trees, advancement::kCount);  // (none is outside of every tree)
}

// ---------------------------------------------------------------------------- the packets

TEST(Advancements, AnAdvancementIsSentAsItsCodecWritesIt) {
    // story/root.json. A root has a background, this one no toast: flags 1. Its place, by hand: iron_tools stands over the middle
    // of enchant_item (0) and shiny_gear (1); lava_bucket begins a row below shiny_gear, for enter_the_nether is as deep as that;
    // and obtain_armor one below lava_bucket: 0.5, 2 and 3. Whoever is above them is in the middle of the outer two: 1.75.
    const Bytes story = utf("minecraft:story/root") + Bytes{0} +                                    // no parent
                        Bytes{1} + translated("advancements.story.root.title") +                    // a display
                        translated("advancements.story.root.description") +                         //
                        Bytes{items::kGrassBlock, 1, 0, 0} +                                        // ItemStackTemplate
                        Bytes{0} + be32(1) + utf("minecraft:gui/advancements/backgrounds/stone") +  // TASK
                        Bytes{1, 1} + utf("crafting_table") + Bytes{1} +                            // it is reported
                        f32(0.0f) + f32(1.75f);
    EXPECT_EQ(wire("story/root"), story);
    // recipes/building_blocks/oak_planks.json: no display, and no place.
    const Bytes planks = utf("minecraft:recipes/building_blocks/oak_planks") + Bytes{1} + utf("minecraft:recipes/root") +
                         Bytes{0} + Bytes{1, 2} + utf("has_the_recipe") + utf("has_logs") + Bytes{0} + f32(0.0f) + f32(0.0f);
    EXPECT_EQ(wire("recipes/building_blocks/oak_planks"), planks);
    // adventure/hero_of_the_village.json: a hidden challenge (toast and hidden: 6), whose icon is a banner with four components
    // in the order of the file. A pattern is a Holder (its id and one), a colour a DyeColor's id.
    const auto layer = [](u32 which, u8 dye) { return Bytes{static_cast<u8>(which + 1), dye}; };
    constexpr u8 kGray = 7, kLightGray = 8, kCyan = 9, kBlack = 15;
    const Bytes banner = id16(items::kWhiteBanner) + Bytes{1, 4, 0} + Bytes{component::kBannerPatterns, 8} +
                         layer(pattern::kRhombus, kCyan) + layer(pattern::kStripeBottom, kLightGray) +
                         layer(pattern::kStripeCenter, kGray) + layer(pattern::kBorder, kLightGray) +
                         layer(pattern::kStripeMiddle, kBlack) + layer(pattern::kHalfHorizontal, kLightGray) +
                         layer(pattern::kCircle, kLightGray) + layer(pattern::kBorder, kBlack) + Bytes{component::kItemName} +
                         translated("block.minecraft.ominous_banner") + Bytes{component::kRarity, 1} +
                         Bytes{component::kTooltipDisplay, 1, 0, 1, component::kBannerPatterns};
    Bytes hero = wire("adventure/hero_of_the_village");
    hero.resize(hero.size() - 8);  // (where it stands goes by a dozen siblings)
    const Bytes challenge = utf("minecraft:adventure/hero_of_the_village") + Bytes{1} +
                            utf("minecraft:adventure/voluntary_exile") + Bytes{1} +
                            translated("advancements.adventure.hero_of_the_village.title") +
                            translated("advancements.adventure.hero_of_the_village.description") + banner + Bytes{1} + be32(6) +
                            Bytes{1, 1} + utf("hero_of_the_village") + Bytes{1};
    EXPECT_EQ(hero, challenge);
    // ...craft_decorated_pot_using_only_sherds.json: a pot with a sherd in front and one on its left (PotDecorations: back, left,
    // right, front - an optional template each).
    const Bytes pot = id16(items::kDecoratedPot) + Bytes{1, 1, 0} + Bytes{component::kPotDecorations, 0, 1} +
                      id16(items::kHeartPotterySherd) + Bytes{1, 0, 0} + Bytes{0, 1} + id16(items::kExplorerPotterySherd) +
                      Bytes{1, 0, 0};
    const Bytes sherds = wire("adventure/craft_decorated_pot_using_only_sherds");
    EXPECT_NE(std::search(sherds.begin(), sherds.end(), pot.begin(), pot.end()), sherds.end());
}

// Every one of them reads to its end, and says of itself what the tables say.
TEST(Advancements, AllOfThemReadToTheirEnd) {
    std::vector<u32> roots;
    for (u32 a = 0; a < advancement::kCount; ++a) {
        const Sent& sent = all_sent()[a];
        EXPECT_EQ(sent.id, advancement::id(a));
        const u32 parent = advancement::parent(a);
        EXPECT_EQ(sent.has_parent, parent != advancement::kNone) << sent.id;
        if (sent.has_parent) {
            EXPECT_EQ(sent.parent, advancement::id(parent)) << sent.id;
        } else {
            roots.push_back(a);
        }
        EXPECT_EQ(sent.background.empty(), sent.has_parent || !sent.shown) << sent.id;  // Advancement.validate
        EXPECT_EQ(sent.telemetry, sent.shown) << sent.id;
        EXPECT_LT(sent.frame, 3u) << sent.id;
        // AdvancementRequirements.validate: what is asked for are its criteria, all of them and nothing else.
        std::set<std::string> asked, there;
        for (const auto& any_of : sent.requirements) asked.insert(any_of.begin(), any_of.end());
        const advancement::Range r = advancement::criteria(a);
        for (u32 c = r.first; c < r.first + r.count; ++c) there.emplace(advancement::criterion_name(c));
        EXPECT_EQ(asked, there) << sent.id;
        // Where it is drawn: as far to the right as it is deep in its tree.
        u32 depth = 0;
        for (u32 up = parent; up != advancement::kNone; up = advancement::parent(up)) ++depth;
        EXPECT_EQ(sent.x, sent.shown ? static_cast<float>(depth) : 0.0f) << sent.id;
        EXPECT_GE(sent.y, 0.0f) << sent.id;
    }
    ASSERT_EQ(roots.size(), 6u);
    // ...and two that are as deep in one tree are a whole step apart at the least, whoever's children they are.
    for (const u32 root : roots) {
        std::map<float, std::vector<float>> columns;
        for (const u16 a : advancement::below(root))
            if (all_sent()[a].shown) columns[all_sent()[a].x].push_back(all_sent()[a].y);
        for (auto& [x, ys] : columns) {
            std::sort(ys.begin(), ys.end());
            for (usize i = 1; i < ys.size(); ++i) EXPECT_GE(ys[i] - ys[i - 1], 1.0f) << advancement::id(root) << " at " << x;
        }
    }
}

// TreeNodePosition over the tree of the end, worked out by hand. Of kill_dragon's four the first two and the last have nobody
// below them, and each is a step under the one before: 0, 1, 2, 3. What is below the gateway - the city, and its two at 0 and 1,
// so the city at a half - is moved down with it, by one and a half. Who has several is in the middle of the first and the last of
// them.
TEST(Advancements, TheTreeOfTheEndLiesAsItIsWorkedOutByHand) {
    const std::map<std::string, std::pair<float, float>> expected = {
        {"root", {0, 1.5f}},       {"kill_dragon", {1, 1.5f}},    {"dragon_breath", {2, 0}},
        {"dragon_egg", {2, 1}},    {"enter_end_gateway", {2, 2}}, {"respawn_dragon", {2, 3}},
        {"find_end_city", {3, 2}}, {"elytra", {4, 1.5f}},         {"levitate", {4, 2.5f}}};
    std::map<std::string, std::pair<float, float>> lies;
    for (const Sent& sent : all_sent())
        if (sent.id.starts_with("minecraft:end/")) lies[sent.id.substr(14)] = {sent.x, sent.y};
    EXPECT_EQ(lies, expected);
}

TEST(Advancements, WhatIsToldIsOnePacketOfAllOfIt) {
    Advancements a;
    Advancements::News news;
    // Somebody who is new is told nothing, and that was the first packet of its advancements all the same (flushDirty).
    EXPECT_FALSE(a.news(news));
    EXPECT_EQ(a.award(criterion("story/root", "crafting_table"), 1766491234567), Advancements::Award::kDone);
    ASSERT_TRUE(a.news(news));
    EXPECT_FALSE(news.reset);
    const auto body = [&](bool show) {
        const UpdateAdvancements packet{news, a, show};
        base::ByteBuf buf;
        u8* const end = packet.encode(buf.reserve(packet.bound()));
        EXPECT_LE(static_cast<usize>(end - buf.data), packet.bound());
        return Bytes(buf.data, end);
    };
    // The root and the two below it, in the order in which a HashSet has them; nothing is removed; how far it is with the three.
    const auto told = [](std::string_view id, std::string_view name) { return utf(id) + Bytes{1} + utf(name); };
    const Bytes three = Bytes{0, 3} + wire("story/mine_stone") + wire("story/upgrade_tools") + wire("story/root") + Bytes{0} +
                        Bytes{3} + told("minecraft:story/mine_stone", "get_stone") + Bytes{0} +
                        told("minecraft:story/upgrade_tools", "stone_pickaxe") + Bytes{0} +
                        told("minecraft:story/root", "crafting_table") + Bytes{1} + be64(1766491234567) + Bytes{1};
    EXPECT_EQ(body(true), three);
    EXPECT_FALSE(a.news(news));  // (and once)

    EXPECT_TRUE(a.revoke(criterion("story/root", "crafting_table")));
    ASSERT_TRUE(a.news(news));
    const Bytes gone = Bytes{0, 0, 3} + utf("minecraft:story/mine_stone") + utf("minecraft:story/upgrade_tools") +
                       utf("minecraft:story/root") + Bytes{0, 0};
    EXPECT_EQ(body(false), gone);
    EXPECT_EQ(static_cast<u32>(UpdateAdvancements::kId), static_cast<u32>(proto::ids::play::cb::kUpdateAdvancements));

    // Everything at once is a frame's to hold still, deflated or not (kMaxFrame).
    for (u32 c = 0; c < advancement::kCriteria; ++c) a.award(c, 1766491234567);
    ASSERT_TRUE(a.news(news));
    EXPECT_EQ(news.added.size(), advancement::kCount);
    EXPECT_EQ(news.progress.size(), advancement::kCount);
    base::ByteBuf frame;
    EXPECT_TRUE(proto::try_write_packet(frame, proto::kNoCompression, UpdateAdvancements{news, a, true}));
}

TEST(Advancements, TheTabsPackets) {
    base::ByteBuf buf;
    const auto selects = [&](std::string_view tab) {
        const proto::cb::SelectAdvancementsTab p{tab};
        u8* const end = p.encode(buf.reserve(p.bound()));
        EXPECT_LE(static_cast<usize>(end - buf.data), p.bound());
        return Bytes(buf.data, end);
    };
    EXPECT_EQ(selects("minecraft:end/root"), Bytes{1} + utf("minecraft:end/root"));
    EXPECT_EQ(selects(""), Bytes{0});

    const auto seen = [](const Bytes& bytes, bool ok) {
        proto::Reader r(bytes.data(), bytes.size());
        const proto::sb::SeenAdvancements s = proto::sb::SeenAdvancements::decode(r);
        EXPECT_EQ(r.done(), ok);
        return s;
    };
    const Bytes opened = Bytes{0} + utf("story/root");
    const proto::sb::SeenAdvancements s = seen(opened, true);
    EXPECT_EQ(s.action, proto::sb::SeenAdvancements::kOpenedTab);
    EXPECT_EQ(s.tab.ns, "minecraft");
    EXPECT_EQ(s.tab.path, "story/root");
    EXPECT_NE(seen({1}, true).action, proto::sb::SeenAdvancements::kOpenedTab);  // CLOSED_SCREEN, and nothing behind it
    seen(Bytes{1} + utf("story/root"), false);
    seen({0}, false);
    seen({2}, false);                           // (readEnum: there are two)
    seen(Bytes{0} + utf("Story/root"), false);  // (readIdentifier)

    // setSelectedTab: a root that is shown, or none; said when it is another than it was.
    Advancements a;
    EXPECT_EQ(a.tab(), advancement::kNone);
    EXPECT_FALSE(a.select_tab(named("story/mine_stone")));  // (none, as before)
    EXPECT_TRUE(a.select_tab(named("story/root")));
    EXPECT_FALSE(a.select_tab(named("story/root")));
    EXPECT_EQ(a.tab(), named("story/root"));
    EXPECT_TRUE(a.select_tab(named("nether/root")));
    EXPECT_TRUE(a.select_tab(named("recipes/root")));  // (a root with no display is no tab)
    EXPECT_EQ(a.tab(), advancement::kNone);
}

// ---------------------------------------------------------------------------- who is shown which

TEST(Advancements, VisibilityOnTreesByHand) {
    struct Node {
        u32 parent;
        bool done = false, hidden = false, shown = true;
    };
    constexpr u32 kTop = advancement::kNone;
    const auto visible = [](const std::vector<Node>& tree) {
        std::string out(tree.size(), '?');
        evaluate_visibility(
            static_cast<u32>(tree.size()), [&](u32 i) { return tree[i].parent; }, [&](u32 i) { return tree[i].shown; },
            [&](u32 i) { return tree[i].hidden; }, [&](u32 i) { return tree[i].done; },
            [&](u32 i, bool is) { out[i] = is ? '+' : '-'; });
        return out;
    };
    // One below the other: with nothing done nothing is shown; else whatever is above what is done, and two below it.
    EXPECT_EQ(visible({{kTop}, {0}, {1}, {2}, {3}}), "-----");
    EXPECT_EQ(visible({{kTop, true}, {0}, {1}, {2}, {3}}), "+++--");
    EXPECT_EQ(visible({{kTop}, {0, true}, {1}, {2}, {3}}), "++++-");
    EXPECT_EQ(visible({{kTop}, {0}, {1}, {2}, {3, true}}), "+++++");
    // A hidden one is not there until it is done, or something below it - and nor is who would be there for what is above it.
    EXPECT_EQ(visible({{kTop, true}, {0, false, true}, {1}, {2}}), "+---");
    EXPECT_EQ(visible({{kTop, true}, {0}, {1, false, true}, {2}}), "++--");
    EXPECT_EQ(visible({{kTop}, {0, true, true}, {1}, {2}, {3}}), "++++-");
    EXPECT_EQ(visible({{kTop}, {0, false, true}, {1, true}, {2}}), "++++");
    // One without a display is shown when it is done, too (a client is sent it and draws nothing) - but it shows nobody else,
    // done or not: that it has none is asked for before anything.
    EXPECT_EQ(visible({{kTop, true}, {0, false, false, false}, {1}}), "+--");
    EXPECT_EQ(visible({{kTop}, {0, true, false, false}, {1}, {2}}), "++--");
    // Two branches: what is done in one shows the root, and of the other nothing.
    EXPECT_EQ(visible({{kTop}, {0}, {1, true}, {0}, {3}}), "+++--");
    EXPECT_EQ(visible({{kTop, true}, {0}, {1}, {2}, {0, false, true}, {4}}), "+++---");
}

// ---------------------------------------------------------------------------- a player's progress

TEST(Advancements, OneOfEachListIsEnough) {
    Advancements a;
    using Award = Advancements::Award;
    // salvage_sherd: one of six places, and the sherd.
    const u32 sherd = named("adventure/salvage_sherd");
    EXPECT_EQ(a.award(criterion("adventure/salvage_sherd", "desert_well"), 1), Award::kMet);
    EXPECT_FALSE(a.done(sherd));
    EXPECT_FALSE(a.listening(criterion("adventure/salvage_sherd", "desert_well")));  // (it is met: it listens no more)
    EXPECT_TRUE(a.listening(criterion("adventure/salvage_sherd", "desert_pyramid")));
    EXPECT_EQ(a.award(criterion("adventure/salvage_sherd", "desert_well"), 2), Award::kNothing);
    EXPECT_EQ(a.met_at(criterion("adventure/salvage_sherd", "desert_well")), 1);
    EXPECT_EQ(a.award(criterion("adventure/salvage_sherd", "has_sherd"), 3), Award::kDone);
    EXPECT_TRUE(a.done(sherd));
    EXPECT_FALSE(a.listening(criterion("adventure/salvage_sherd", "desert_pyramid")));  // (nobody does, of one that is done)
    // One more is met - by a command - and changes nothing of that; then the first may go without its being undone.
    EXPECT_EQ(a.award(criterion("adventure/salvage_sherd", "trail_ruins_rare"), 4), Award::kMet);
    EXPECT_TRUE(a.revoke(criterion("adventure/salvage_sherd", "desert_well")));
    EXPECT_FALSE(a.revoke(criterion("adventure/salvage_sherd", "desert_well")));
    EXPECT_TRUE(a.done(sherd));
    EXPECT_FALSE(a.listening(criterion("adventure/salvage_sherd", "desert_well")));
    // ...and with the last of the six it is: whoever is not met listens again.
    EXPECT_TRUE(a.revoke(criterion("adventure/salvage_sherd", "trail_ruins_rare")));
    EXPECT_FALSE(a.done(sherd));
    EXPECT_TRUE(a.listening(criterion("adventure/salvage_sherd", "desert_well")));
    EXPECT_FALSE(a.listening(criterion("adventure/salvage_sherd", "has_sherd")));
}

// Anything awarded and revoked, against the model: what changed, who is done, who listens, a bit a trigger - and what a client
// has when it has been told is what vanilla's evaluator, run anew over all of it, says it is to have.
TEST(Advancements, ProgressIsTheModels) {
    std::mt19937 random(20261223);
    const auto draw = [&](u32 n) { return static_cast<u32>(random() % n); };
    for (u32 round = 0; round < 6; ++round) {
        Advancements a;
        Model m;
        Client client;
        std::set<u32> changed;
        std::map<u32, i64> when;
        EXPECT_EQ(a.listens(), triggers_of(a));
        // (Among all of them few are ever done: half the rounds stay with the criteria of a few advancements.)
        std::vector<u32> pool;
        for (u32 i = 0; round % 2 == 0 && i < 40; ++i) {
            const advancement::Range r = advancement::criteria(draw(i % 4 ? advancement::gen::kShown : advancement::kCount));
            for (u32 c = r.first; c < r.first + r.count; ++c) pool.push_back(c);
        }
        for (u32 step = 0; step < 4000; ++step) {
            const u32 c = pool.empty() ? draw(advancement::kCriteria) : pool[draw(static_cast<u32>(pool.size()))];
            const u32 of = advancement::of(c);
            const bool was_done = m.done(of);
            if (draw(100) < (step / 1000 % 2 ? 30u : 75u)) {
                const bool is_new = m.met.insert(c).second;
                if (is_new) changed.insert(of), when[c] = step;
                const Advancements::Award expected = !is_new                   ? Advancements::Award::kNothing
                                                     : !was_done && m.done(of) ? Advancements::Award::kDone
                                                                               : Advancements::Award::kMet;
                ASSERT_EQ(a.award(c, step), expected) << advancement::id(of);
            } else {
                const bool was = m.met.erase(c) != 0;
                if (was) changed.insert(of), when.erase(c);
                ASSERT_EQ(a.revoke(c), was) << advancement::id(of);
            }
            ASSERT_EQ(a.done(of), m.done(of)) << advancement::id(of);
            const advancement::Range r = advancement::criteria(of);
            for (u32 k = r.first; k < r.first + r.count; ++k) {
                ASSERT_EQ(a.met(k), m.met.contains(k));
                ASSERT_EQ(a.listening(k), !m.met.contains(k) && !m.done(of)) << advancement::id(of);  // registerListeners
            }
            const auto first = m.met.lower_bound(r.first);  // AdvancementProgress.hasProgress
            ASSERT_EQ(a.begun(of), first != m.met.end() && *first < r.first + r.count) << advancement::id(of);
            ASSERT_EQ(a.begun(), !m.met.empty());
            if (step % 200 == 0) {
                ASSERT_EQ(a.listens(), triggers_of(a));
            }
            if (draw(100) != 0) continue;
            Advancements::News news;
            const std::set<u32> had = client.has, has = visible_to(m);
            const bool any = a.news(news);
            client.take(news, a);
            ASSERT_EQ(client.has, has);
            std::set<u32> told(news.progress.begin(), news.progress.end()), expected;
            for (const u32 x : has)
                if (changed.contains(x) || !had.contains(x)) expected.insert(x);
            EXPECT_EQ(told, expected);  // what changed of those it has, and all of those it is given
            EXPECT_EQ(any, !told.empty() || had != has);
            for (const auto& [x, progress] : client.progress) {
                if (!has.contains(x)) continue;
                const advancement::Range q = advancement::criteria(x);
                std::map<u32, i64> mine;
                for (u32 k = q.first; k < q.first + q.count; ++k)
                    if (m.met.contains(k)) mine[k] = when[k];
                ASSERT_EQ(progress, mine) << advancement::id(x);
            }
            changed.clear();
        }
        ASSERT_EQ(a.listens(), triggers_of(a));
        // What is written of it now, with much taken away again, is read back; and of all of it taken away there is nothing.
        base::ByteBuf file;
        a.save(file);
        Advancements back;
        ASSERT_TRUE(back.load({file.data, file.len}));
        for (u32 c = 0; c < advancement::kCriteria; ++c) ASSERT_EQ(back.met(c), m.met.contains(c));
        for (const u32 c : m.met) a.revoke(c);
        EXPECT_FALSE(a.begun());
        file.clear();
        a.save(file);
        EXPECT_EQ(file.len, 0u);
        EXPECT_EQ(a.listens(), Advancements().listens());
    }
}

// With nothing left to listen for its bit is gone, and comes back with the first that is.
TEST(Advancements, ATriggerIsHeardWhileAnythingListens) {
    Advancements a;
    EXPECT_TRUE(a.listens() >> trigger::kUsedTotem & 1);
    std::vector<u32> totems;
    for (u32 c = 0; c < advancement::kCriteria; ++c)
        if (advancement::trigger_of(c) == trigger::kUsedTotem) totems.push_back(c);
    ASSERT_FALSE(totems.empty());
    for (const u32 c : totems) a.award(c, 0);
    EXPECT_FALSE(a.listens() >> trigger::kUsedTotem & 1);
    a.revoke(totems.back());
    EXPECT_TRUE(a.listens() >> trigger::kUsedTotem & 1);
    for (u32 c = 0; c < advancement::kCriteria; ++c) a.award(c, 0);
    EXPECT_EQ(a.listens(), 0u);
}

// Whoever has the five roots, and with them the two below each, is sent 87 advancements, in the order in which a HashSet has
// them: so the tabs of its screen lie. (31 * namespace + path of String.hashCode; the order below is java.util.HashSet's own.)
TEST(Advancements, TheTabsLieInTheOrderOfASet) {
    Advancements a;
    for (const std::string_view tree : {"story", "nether", "end", "adventure", "husbandry"}) {
        const advancement::Range r = advancement::criteria(named(std::string(tree) + "/root"));
        for (u32 c = r.first; c < r.first + r.count; ++c) a.award(c, 0);
    }
    Advancements::News news;
    ASSERT_TRUE(a.news(news));
    EXPECT_EQ(news.added.size(), 87u);
    // (Of each it is told how far it is. Where one stands there that is not done nobody sees: WhatIsDoneIsToldInVanillasOrder.)
    EXPECT_EQ(std::set<u32>(news.progress.begin(), news.progress.end()), std::set<u32>(news.added.begin(), news.added.end()));
    std::vector<std::string_view> roots;
    for (const u16 x : news.added)
        if (advancement::parent(x) == advancement::kNone) roots.push_back(advancement::id(x));
    EXPECT_EQ(roots, (std::vector<std::string_view>{"minecraft:end/root", "minecraft:nether/root", "minecraft:husbandry/root",
                                                    "minecraft:adventure/root", "minecraft:story/root"}));
    // ...and of any number of them each stands behind whoever is in a lower bucket of a table no more than three quarters full.
    const auto in_order = [&](const std::vector<u16>& all) {
        usize buckets = 16;
        while (static_cast<double>(all.size()) > 0.75 * static_cast<double>(buckets)) buckets *= 2;
        return std::is_sorted(all.begin(), all.end(), [&](u16 x, u16 y) {
            return (JavaSet::hash(x) & (buckets - 1)) < (JavaSet::hash(y) & (buckets - 1));
        });
    };
    EXPECT_TRUE(in_order(news.added));
    for (u32 c = 0; c < advancement::kCriteria; ++c) a.award(c, 0);
    ASSERT_TRUE(a.news(news));
    EXPECT_TRUE(in_order(news.added) && in_order(news.progress));
    for (u32 c = 0; c < advancement::kCriteria; ++c) a.revoke(c);
    ASSERT_TRUE(a.news(news));
    EXPECT_EQ(news.removed.size(), advancement::kCount);
    EXPECT_TRUE(in_order(news.removed));
}

// What is done slides in at the corner of a screen in the order in which its client reads it, and that is the order of two of
// vanilla's sets, one after the other: PlayerAdvancements.progressChanged, and the map of the packet.
TEST(Advancements, WhatIsDoneIsToldInVanillasOrder) {
    using Ids = std::vector<std::string_view>;
    Advancements::News news;
    const auto award_all = [](Advancements& a, const Ids& ids) {
        u32 nth = 0;
        for (const std::string_view id : ids) {
            const advancement::Range r = advancement::criteria(named(id));
            for (u32 c = r.first; c < r.first + r.count; ++c) a.award(c, 1766491234567, ++nth);
        }
    };
    // `/advancement grant ... until story/lava_bucket`: who is above it, from its parent up, then itself. smelt_iron and it are
    // in one bucket of sixteen (3; mine_stone 6, upgrade_tools 12, root 15), and go as they were awarded - whichever was first.
    Advancements until, before;
    award_all(until, {"story/smelt_iron", "story/upgrade_tools", "story/mine_stone", "story/root", "story/lava_bucket"});
    ASSERT_TRUE(until.news(news));
    EXPECT_EQ(done_in(news.progress, until),
              (Ids{"story/smelt_iron", "story/lava_bucket", "story/mine_stone", "story/upgrade_tools", "story/root"}));
    award_all(before, {"story/lava_bucket", "story/smelt_iron", "story/mine_stone"});
    ASSERT_TRUE(before.news(news));
    EXPECT_EQ(done_in(news.progress, before), (Ids{"story/lava_bucket", "story/smelt_iron", "story/mine_stone"}));

    // Of anything, in any order, for somebody who has been here for long: what changed is a set that keeps the buckets it once
    // had use for, and then those say more than who was first.
    std::mt19937 random(20261224);
    const auto draw = [&](u32 n) { return static_cast<u32>(random() % n); };
    Advancements a;
    Model m;
    JavaSet changed;
    u32 shared = 0;  // (how often two that are done stood in one bucket of the packet's: else this says nothing)
    for (u32 round = 0; round < 120; ++round) {
        std::set<u32> had = visible_to(m);
        const auto told = [&] {
            const bool any = a.news(news);
            const std::set<u32> has = visible_to(m);
            for (const u32 x : has)
                if (!had.contains(x)) changed.add(static_cast<u16>(x));
            JavaSet packet;
            for (const u16 x : changed.all())
                if (has.contains(x)) packet.add(x);
            changed.clear();
            had = has;
            return std::pair(any, packet.all());
        };
        u32 nth = 0;
        for (u32 i = round % 40 == 39 ? 200 : 1 + draw(14); i-- > 0;) {
            // (One after the other as a command gives them, or a criterion here and there.)
            const u32 x = draw(5) ? draw(advancement::gen::kShown) : draw(advancement::kCount), some = draw(3);
            const advancement::Range r = advancement::criteria(x);
            for (u32 c = r.first; c < r.first + r.count; ++c) {
                if (some && draw(3) == 0) continue;
                if (m.met.insert(c).second) changed.add(static_cast<u16>(x));
                a.award(c, round, ++nth);
            }
        }
        const auto [any, expected] = told();
        ASSERT_EQ(any, !expected.empty()) << round;
        ASSERT_EQ(done_in(news.progress, a), done_in(expected, a)) << round;
        for (usize i = 1; i < expected.size(); ++i)
            shared += a.done(expected[i]) && (JavaSet::hash(expected[i]) ^ JavaSet::hash(expected[i - 1])) % 16 == 0;
        // Some of it goes again. (What is done still, though one of its criteria is gone, slides in once more: where, is by when
        // it was made, not by when that was taken - so this is not compared.)
        for (u32 i = round % 40 == 39 ? 6000 : 150; i-- > 0;) {
            const u32 c = draw(advancement::kCriteria);
            if (m.met.erase(c)) changed.add(static_cast<u16>(advancement::of(c)));
            a.revoke(c);
        }
        told();
    }
    EXPECT_GT(shared, 50u);
}

// Who is awarded the same in one loop is told the same bytes: they are deflated for the first of them.
TEST(Advancements, WhatSeveralAreToldIsFramedOnce) {
    AdvancementFrame frames;
    const auto body_of = [](const base::ByteBuf& out, i32 threshold) {
        std::span<const u8> frame, body;
        u32 consumed = 0;
        EXPECT_EQ(proto::frame_split(out.data, out.data + out.len, proto::kMaxFrame, frame, consumed), proto::FrameStatus::Ok);
        EXPECT_EQ(consumed, out.len);
        if (threshold < 0) return Bytes(frame.begin(), frame.end());
        EXPECT_TRUE(proto::frame_inflate(frame, threshold, body));
        return Bytes(body.begin(), body.end());
    };
    const auto told = [&](Advancements& a, i32 threshold = 256, bool show = true) {
        Advancements::News news;
        EXPECT_TRUE(a.news(news));
        const UpdateAdvancements packet{news, a, show};
        base::ByteBuf alone, shared;
        EXPECT_TRUE(proto::try_write_packet(alone, threshold, packet));
        frames.write(shared, threshold, packet);
        EXPECT_EQ(body_of(shared, threshold), body_of(alone, threshold));
    };
    const auto somebody = [](i64 when, u32 criteria = advancement::kCriteria) {
        Advancements a;
        for (u32 c = 0; c < criteria; ++c) a.award(c, when, c + 1);
        return a;
    };
    Advancements one = somebody(5), two = somebody(5), three = somebody(5), later = somebody(6), few = somebody(6, 300),
                 quiet = somebody(6, 300);
    told(one), told(two), told(three);
    EXPECT_EQ(frames.framed, 1u);
    told(later);  // (another time...)
    EXPECT_EQ(frames.framed, 2u);
    told(few);                // ...or less of it...
    told(quiet, 256, false);  // ...or that nothing may slide in, or a connection that is not deflated: another packet
    EXPECT_EQ(frames.framed, 4u);
    Advancements plain = somebody(6, 300), last = somebody(6, 300), next = somebody(6, 300);
    told(plain, proto::kNoCompression, false);
    EXPECT_EQ(frames.framed, 5u);
    // What a long one took is given back, and the next is made anew; a short one stays.
    frames.forget_a_long_one();
    told(last, proto::kNoCompression, false);
    EXPECT_EQ(frames.framed, 6u);
    Advancements stone, again;
    stone.award(criterion("story/mine_stone", "get_stone"), 7), again.award(criterion("story/mine_stone", "get_stone"), 7);
    frames.forget_a_long_one();
    told(stone);
    frames.forget_a_long_one();
    told(again);
    EXPECT_EQ(frames.framed, 7u);
    EXPECT_TRUE(next.done(named("adventure/root")));
}

// ---------------------------------------------------------------------------- the file

TEST(Advancements, AFileKeepsWhatIsMetAndWhen) {
    const auto saved = [](const Advancements& a) {
        base::ByteBuf out;
        a.save(out);
        return Bytes(out.data, out.data + out.len);
    };
    Advancements a;
    EXPECT_TRUE(saved(a).empty());  // (as of somebody who is new: vanilla's file has nothing in it)
    const u32 stone = criterion("story/mine_stone", "get_stone"), well = criterion("adventure/salvage_sherd", "desert_well"),
              wood = criterion("recipes/building_blocks/oak_planks", "has_logs");
    a.award(stone, 1766491234567);
    a.award(well, 1766491299999);
    a.award(wood, -1);
    Advancements::News news;
    EXPECT_TRUE(a.news(news));
    const Bytes file = saved(a);
    ASSERT_EQ(file.size(), 1u + 4u + 3u * 12u);
    EXPECT_EQ(Bytes(file.begin(), file.begin() + 5), Bytes({1, 0, 0, 0, 3}));

    Advancements b;
    ASSERT_TRUE(b.load(file));
    EXPECT_TRUE(b.met(stone) && b.met(well) && b.met(wood));
    EXPECT_TRUE(b.done(named("story/mine_stone")) && b.done(named("recipes/building_blocks/oak_planks")));
    EXPECT_FALSE(b.done(named("adventure/salvage_sherd")));
    EXPECT_EQ(b.met_at(stone), 1766491234000);  // whole seconds, as a player that comes back is told by vanilla
    EXPECT_EQ(b.met_at(wood), -1000);
    EXPECT_EQ(b.listens(), triggers_of(b));
    EXPECT_FALSE(b.listening(criterion("recipes/building_blocks/oak_planks", "has_the_recipe")));
    EXPECT_TRUE(b.listening(criterion("adventure/salvage_sherd", "has_sherd")));
    EXPECT_EQ(saved(b), file);
    // applyFrom: who comes back is told all of it anew, as its first packet - of what was only begun, too, where it is visible.
    ASSERT_TRUE(b.news(news));
    EXPECT_TRUE(news.reset);
    Model m;
    m.met = {stone, well, wood};
    EXPECT_EQ(std::set<u32>(news.added.begin(), news.added.end()), visible_to(m));
    EXPECT_TRUE(std::find(news.added.begin(), news.added.end(), named("recipes/root")) != news.added.end());
    EXPECT_FALSE(b.news(news));

    // A file that is none: cut short, longer than it says, of another version, of more than there is of it.
    for (usize n = 1; n < file.size(); ++n) EXPECT_FALSE(Advancements().load(std::span(file).first(n))) << n;
    EXPECT_FALSE(Advancements().load(file + Bytes{0}));
    Bytes other = file;
    other[0] = 2;
    EXPECT_FALSE(Advancements().load(other));
    EXPECT_FALSE(Advancements().load(Bytes{1, 0xFF, 0xFF, 0xFF, 0xFF}));
    // A criterion that a later version has not (or that is a mistake) is passed over, one that stands there twice counts once,
    // and a time is any number.
    Bytes odd = Bytes{1} + be32(4) + be32(0x12345678) + be64(5) + Bytes(file.begin() + 5, file.begin() + 17) +
                Bytes(file.begin() + 5, file.begin() + 9) + be64(0x7FFFFFFFFFFFFFFFull) +
                Bytes(file.begin() + 17, file.begin() + 21) + be64(0x8000000000000000ull);
    Advancements c;
    ASSERT_TRUE(c.load(odd));
    u32 met = 0;
    for (u32 k = 0; k < advancement::kCriteria; ++k) met += c.met(k);
    EXPECT_EQ(met, 2u);
    EXPECT_TRUE(c.met(well) && c.met(stone));
    EXPECT_EQ(c.met_at(stone), -8'000'000'000'000);  // (as far back as a time goes)
    ASSERT_TRUE(c.news(news));
    // ...and so is what the clock says, and how many were awarded by it.
    Advancements d;
    d.award(stone, 0x7FFFFFFFFFFFFFFF, 0xFFFFFFFFu), d.award(well, -0x7FFFFFFFFFFFFFFF - 1, 0xFFFFFFFFu),
        d.award(wood, 1766491234567, 0xFFFFFFFFu);
    EXPECT_EQ(d.met_at(stone), 8'000'000'000'000);
    EXPECT_EQ(d.met_at(well), -8'000'000'000'000);
    EXPECT_EQ(d.met_at(wood), 1766491234567);

    // All of it, there and back.
    Advancements all;
    for (u32 k = 0; k < advancement::kCriteria; ++k) all.award(k, i64{k} * 1000);
    Advancements back;
    ASSERT_TRUE(back.load(saved(all)));
    for (u32 k = 0; k < advancement::kCriteria; ++k) ASSERT_TRUE(back.met(k) && back.met_at(k) == i64{k} * 1000);
    EXPECT_EQ(back.listens(), 0u);
}

// ---------------------------------------------------------------------------- what is said of one

TEST(Advancements, ItsNameIsItsTitleInBrackets) {
    const auto encoded = [](const text::Text& t) {
        base::ByteBuf out;
        t.encode(out);
        return Bytes(out.data, out.data + out.len);
    };
    // Advancement.decorateName: the title shows itself in the colour of its frame, and on a line below what it asks for. (A tag's
    // entries are in the order of a HashMap of their names; a text beside a component stands in a compound of its own.)
    const auto name = [](const std::string& key, std::string_view color) {
        const Bytes tooltip = compound(
            {s("color", color), l("extra", 10, {compound({s("", "\n")}), compound({s("translate", key + ".description")})}),
             s("translate", key + ".title")});
        const Bytes title = compound({entry(10, "hover_event", compound({s("action", "show_text"), entry(10, "value", tooltip)})),
                                      s("translate", key + ".title")});
        return root(10, compound({l("with", 10, {title}), s("color", color), s("translate", "chat.square_brackets")}));
    };
    EXPECT_EQ(encoded(advancement::name(named("story/mine_stone"))), name("advancements.story.mine_stone", "green"));
    EXPECT_EQ(encoded(advancement::name(named("nether/all_effects"))), name("advancements.nether.all_effects", "dark_purple"));
    EXPECT_EQ(encoded(advancement::name(named("nether/create_full_beacon"))),
              name("advancements.nether.create_full_beacon", "green"));
    EXPECT_EQ(advancement::name(named("story/mine_stone")).plain(), "[Stone Age]");
    EXPECT_EQ(advancement::name(named("nether/all_effects")).plain(), "[How Did We Get Here?]");
    EXPECT_EQ(advancement::name(named("recipes/building_blocks/oak_planks")).plain(),
              "minecraft:recipes/building_blocks/oak_planks");
    EXPECT_EQ(encoded(advancement::name(named("recipes/root"))), root(8, str("minecraft:recipes/root")));
}

// ---------------------------------------------------------------------------- how a command names them

namespace {
i32 nothing(cmd::Invocation&) { return 1; }

std::string selector(std::string_view text, cmd::Selector* out = nullptr) {
    cmd::Selector sel;
    cmd::Error err;
    u32 cursor = 0;
    if (!cmd::parse_selector(text, cursor, cmd::Type::kEntities, true, sel, err))
        return err.message.plain() + " @" + std::to_string(err.cursor);
    if (out) *out = sel;
    return "ok " + std::to_string(cursor);
}
}  // namespace

// EntitySelectorOptions, "advancements": both of its forms, the commas that may be missing, and where each mistake is seen.
TEST(Advancements, ASelectorAsksForThem) {
    cmd::Selector sel;
    const auto asks = [&] {
        std::string out;
        for (const auto& p : sel.tests.back().progress)
            out += (p.number == advancement::kNone ? std::string("nothing")
                    : p.criterion                  ? std::string(advancement::id(advancement::of(p.number))) + "." +
                                                         std::string(advancement::criterion_name(p.number))
                                                   : std::string(advancement::id(p.number))) +
                   (p.wanted ? "=1 " : "=0 ");
        return out;
    };
    EXPECT_EQ(selector("@e[advancements={story/root=true}]", &sel), "ok 34");
    EXPECT_EQ(sel.tests.back().kind, cmd::Selector::Test::kAdvancements);
    EXPECT_FALSE(sel.includes_entities);  // (players alone have any)
    EXPECT_EQ(asks(), "minecraft:story/root=1 ");
    EXPECT_EQ(selector("@a[ advancements = { minecraft:story/root = \"false\" , adventure/salvage_sherd = { has_sherd = true "
                       "desert_well=false } } ]",
                       &sel),
              "ok 122");
    EXPECT_EQ(
        asks(),
        "minecraft:adventure/salvage_sherd.desert_well=0 minecraft:adventure/salvage_sherd.has_sherd=1 minecraft:story/root=0 ");
    // Of what is named twice the last word holds; of one that there is not nobody is anything.
    EXPECT_EQ(selector("@a[advancements={story/root={crafting_table=true},story/root=false}]", &sel), "ok 68");
    EXPECT_EQ(asks(), "minecraft:story/root=0 ");
    EXPECT_EQ(selector("@a[advancements={story/root={crafting_table=true,crafting_table=false}}]", &sel), "ok 72");
    EXPECT_EQ(asks(), "minecraft:story/root.crafting_table=0 ");
    EXPECT_EQ(selector("@a[advancements={story/none=false,story/root={none=false},other:x={}}]", &sel), "ok 70");
    EXPECT_EQ(asks(), "nothing=0 nothing=0 nothing=0 ");
    EXPECT_EQ(selector("@a[advancements={story/root={}}]", &sel), "ok 32");  // (it is there, and that is all)
    EXPECT_EQ(asks(), "");
    // Nothing asked for is no predicate, and entities stay.
    EXPECT_EQ(selector("@e[advancements={}]", &sel), "ok 19");
    EXPECT_TRUE(sel.includes_entities);
    EXPECT_NE(sel.tests.back().kind, cmd::Selector::Test::kAdvancements);

    EXPECT_EQ(selector("@a[advancements={},advancements={}]"), "Option 'advancements' isn't applicable here @19");
    EXPECT_EQ(selector("@a[advancements]"), "Expected value for option 'advancements' @3");
    EXPECT_EQ(selector("@a[advancements=true]"), "Expected '{' @16");
    EXPECT_EQ(selector("@a[advancements={story/root}]"), "Expected '=' @27");
    EXPECT_EQ(selector("@a[advancements={story/root=maybe}]"),
              "Invalid boolean: expected 'true' or 'false' but found 'maybe' @28");
    EXPECT_EQ(selector("@a[advancements={story/root=}]"), "Expected boolean @28");
    EXPECT_EQ(selector("@a[advancements={story/root=true"), "Expected '}' @32");
    EXPECT_EQ(selector("@a[advancements={story/root={a}}]"), "Expected '=' @30");
    EXPECT_EQ(selector("@a[advancements={story/root={a=true"), "Expected '}' @35");
    EXPECT_EQ(selector("@a[advancements={story/root={minecraft:creeper=true}}]"),
              "Expected '=' @38");  // (a word: it has no colon)
    // Behind a comma there may be the end, but not a space and the end: then nothing is read as an identifier ("minecraft:").
    EXPECT_EQ(selector("@a[advancements={a=true,}]"), "ok 26");
    EXPECT_EQ(selector("@a[advancements={a=true, }]"), "Expected '=' @25");
}

// `advancement` and `criterion` in the tree a client is sent: an element of a registry it has nothing of, and a text the server
// is asked for.
TEST(Advancements, TheTreeNamesTheirRegistry) {
    cmd::Registry r;
    r.add("a only <advancement:advancement> [<criterion:criterion>]", cmd::kAll, &nothing);
    base::ByteBuf out;
    r.encode_tree(cmd::kOwners, out);
    proto::Reader rd(out.data, out.len);
    rd.varint();
    ASSERT_EQ(rd.varint(), 5u);
    const auto node = [&](u8 flags, std::vector<u32> children, std::string_view name) {
        EXPECT_EQ(rd.u8v(), flags) << name;
        ASSERT_EQ(rd.varint(), children.size());
        for (const u32 c : children) EXPECT_EQ(rd.varint(), c);
        if (!name.empty()) {
            EXPECT_EQ(rd.str(99), name);
        }
    };
    constexpr u8 kLiteral = 1, kArgument = 2, kRuns = 4, kSuggests = 16;
    node(0, {1}, "");
    node(kLiteral, {2}, "a");
    node(kLiteral, {3}, "only");
    node(kArgument | kRuns, {4}, "advancement");
    EXPECT_EQ(rd.varint(), proto::gen::command::argument::kResource);
    EXPECT_EQ(rd.str(99), "minecraft:advancement");
    node(kArgument | kRuns | kSuggests, {}, "criterion");
    EXPECT_EQ(rd.varint(), proto::gen::command::argument::kGreedyString);
    EXPECT_EQ(rd.varint(), proto::gen::command::suggestion::kAskServer);
    EXPECT_EQ(rd.varint(), 0u);
    EXPECT_TRUE(rd.done());

    cmd::Parsed p;
    r.parse("a only story/no_such x", cmd::kAll, p);  // ResourceArgument.parse: the error stands behind the name
    ASSERT_FALSE(p.run);
    EXPECT_EQ(p.error.message.plain(), "Can't find element 'minecraft:story/no_such' of type 'minecraft:advancement'");
    EXPECT_EQ(p.error.cursor, 20);
    r.parse("a only story/root any thing at all", cmd::kAll, p);
    ASSERT_TRUE(p.run);
    EXPECT_EQ(p.steps[2].value.text, "minecraft:story/root");
    EXPECT_EQ(p.steps[3].value.text, "any thing at all");
    // SharedSuggestionProvider.suggest, of words that are no identifiers: a part behind a '.', a '_' or a '/' is found, one
    // behind a ':' is not.
    EXPECT_TRUE(cmd::suggests_word("", "minecraft:old_growth"));
    EXPECT_TRUE(cmd::suggests_word("minecraft:ol", "minecraft:old_growth"));
    EXPECT_TRUE(cmd::suggests_word("gro", "minecraft:old_growth"));
    EXPECT_FALSE(cmd::suggests_word("old", "minecraft:old_growth"));
}
