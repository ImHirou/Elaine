// SPDX-License-Identifier: GPL-3.0-or-later
// A world's packs, found and read (server/packs/repository.hpp, reader.hpp), and handed to games by the hub's keeper
// (keeper.hpp). The packs are written into a directory of the test's own.
#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <thread>

#include "../temp_dir.hpp"
#include "server/commands/command.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/keeper.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/reader.hpp"
#include "server/packs/repository.hpp"
#include "server/packs/resources.hpp"
#include "server/packs/start.hpp"
#include "server/packs/tags.hpp"
#include "server/packs/templates.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"
#include "server/tests/registry.hpp"
#include "world/region.hpp"

using namespace server;
using namespace server::packs;
namespace fs = std::filesystem;

namespace {

const std::string kMeta = "{\"pack\":{\"description\":\"a pack\",\"min_format\":121,\"max_format\":121}}";
using Strings = std::vector<std::string>;

struct Packs : testing::Test {
    TempDir dir;
    Place place{dir.path + "/datapacks", dir.path + "/allowed_symlinks.txt"};

    void put(const std::string& path, const std::string& text) const {
        const fs::path at = place.folder + "/" + path;
        fs::create_directories(at.parent_path());
        std::ofstream(at, std::ios::binary) << text;
    }
    Repository look() const {
        Repository all;
        all.available = discover(place);
        return all;
    }
    static Strings ids(const Repository& all) {
        Strings out;
        for (const Pack& p : all.available) out.push_back(p.id);
        return out;
    }
    // (The program's own is always among them: beneath all others where a test says nothing of it.)
    std::shared_ptr<const Library> read(Strings on, u32* broken = nullptr) const {
        if (std::find(on.begin(), on.end(), kVanilla) == on.end()) on.emplace(on.begin(), kVanilla);
        const Resources all(look().those(on));
        u32 wrong = 0;
        std::shared_ptr<const Library> library = read_library(&all, {}, 1, wrong);
        if (broken) *broken = wrong;
        return library;
    }
    // The files a view has of a folder: "id = what stands in each of its stack, the lowest first" - of the jar's own "(jar)", and
    // those of which no pack says anything are left out.
    static Strings view(const Resources& all, std::string_view folder, std::string_view ending = ".json") {
        Strings out;
        all.each(folder, ending, [&](const std::string& id, std::span<const Resources::Resource> stack) {
            if (stack.size() == 1 && all.own(stack[0])) return;
            std::string line = id + " =";
            for (const Resources::Resource& r : stack) {
                std::string bytes, why;
                EXPECT_TRUE(all.read(r, bytes, why)) << why;
                line += all.own(r) ? " (jar)" : " " + bytes;
            }
            out.push_back(line);
        });
        return out;
    }
    // What a pack says of a name (the jar's is none).
    static const LootTable* table(const std::shared_ptr<const Library>& l, std::string_view id) {
        return l->loot->tables.named(id);
    }
    static const LootCondition* predicate(const std::shared_ptr<const Library>& l, std::string_view id) {
        return l->loot->predicates.named(id);
    }
    static Strings lines(const std::shared_ptr<const Library>& l, std::string_view id) {
        const Function* const f = l->function(id);
        return f ? f->lines : Strings{"(none)"};
    }
};

}  // namespace

// ---------------------------------------------------------------------------- what there is

TEST_F(Packs, AWorldWithoutAnyHasTheProgramsOwn) {
    const Repository all = look();
    EXPECT_EQ(ids(all), (Strings{"minecart_improvements", "redstone_experiments", "trade_rebalance", "vanilla"}));
    EXPECT_TRUE(fs::is_directory(place.folder));  // (createDirectoriesSafe)
}

TEST_F(Packs, WhatIsNoPackIsPassedOver) {
    put("good/pack.mcmeta", kMeta);
    put("no_meta/data/a/function/x.mcfunction", "");
    put("bad_meta/pack.mcmeta", "{");
    put("a_file.txt", "");
    put("no_archive.zip", "this is no archive");
    EXPECT_EQ(ids(look()), (Strings{"file/good", "minecart_improvements", "redstone_experiments", "trade_rebalance", "vanilla"}));
}

TEST_F(Packs, ALinkIsFollowedOnlyWhereThatIsAllowed) {
    put("good/pack.mcmeta", kMeta);
    fs::create_directories(dir.path + "/elsewhere/pack");
    std::ofstream(dir.path + "/elsewhere/pack/pack.mcmeta") << kMeta;
    std::error_code ec;
    fs::create_directory_symlink(dir.path + "/elsewhere/pack", place.folder + "/linked", ec);
    if (ec) GTEST_SKIP() << "no links here";
    fs::create_directories(place.folder + "/inside/data");
    std::ofstream(place.folder + "/inside/pack.mcmeta") << kMeta;
    fs::create_symlink(dir.path + "/elsewhere/pack/pack.mcmeta", place.folder + "/inside/data/linked.json", ec);
    const auto worlds = [&] {
        Strings out = ids(look());
        std::erase_if(out, [](const std::string& id) { return !id.starts_with("file/"); });
        return out;
    };
    EXPECT_EQ(worlds(), (Strings{"file/good"}));
    std::ofstream(place.links) << "# where packs may lie\n" << dir.path << "/elsewhere/\n";
    EXPECT_EQ(worlds(), (Strings{"file/good", "file/inside", "file/linked"}));
    std::ofstream(place.links) << "[glob]" << dir.path << "/else*/pack\n";
    EXPECT_EQ(worlds(), (Strings{"file/good", "file/linked"}));
    std::ofstream(place.links) << "[regex].*/(pack|other)\n";
    EXPECT_EQ(worlds(), (Strings{"file/good", "file/linked"}));
    std::ofstream(place.links) << dir.path << "/elsewhere/\n[what]is this\n";  // with a mistake in it nothing is
    EXPECT_EQ(worlds(), (Strings{"file/good"}));
}

TEST(PackRepository, WhichAreOnAsAWorldIsOpened) {
    Repository all;
    for (const char* id : {"file/a", "file/b", "file/c", "minecart_improvements", "vanilla"}) {
        Pack p;
        p.id = id;
        if (p.id == "vanilla") p.source = Pack::kBuiltIn;
        if (p.id == "minecart_improvements") p.source = Pack::kFeature, p.features = {"minecraft:minecart_improvements"};
        if (p.id == "file/c") p.features = {"minecraft:trade_rebalance"};
        all.available.push_back(p);
    }
    configure(all, {{"vanilla"}, {}}, false);
    EXPECT_EQ(all.selected, (Strings{"vanilla", "file/a", "file/b"}));  // what is new is switched on, what needs a feature is not
    EXPECT_EQ(all.config(), (Config{{"vanilla", "file/a", "file/b"}, {"file/c", "minecart_improvements"}}));
    configure(all, {{"file/b", "file/gone", "vanilla", "minecart_improvements"}, {"file/a"}}, false);
    EXPECT_EQ(all.selected, (Strings{"file/b", "vanilla"}));
    EXPECT_EQ(with_new(all, {{}, {"file/c", "minecart_improvements"}}), (Strings{"file/b", "vanilla", "file/a"}));
    configure(all, {{"file/a"}, {"vanilla"}}, false);
    EXPECT_EQ(all.selected, (Strings{"vanilla", "file/a", "file/b"}));  // never without its own
    configure(all, {{"file/a"}, {}}, true);
    EXPECT_EQ(all.selected, (Strings{"vanilla"}));
}

TEST(PackRepository, ANameAsItIsTyped) {
    EXPECT_EQ(as_typed("vanilla"), "vanilla");
    EXPECT_EQ(as_typed("file/a b.zip"), "\"file/a b.zip\"");
    EXPECT_EQ(as_typed("a\"b\\"), "\"a\\\"b\\\\\"");
}

// ---------------------------------------------------------------------------- all of it as one

// Kinds that nobody reads here yet: the packs are laid over one another whatever a file is.
TEST_F(Packs, AViewHasWhateverLiesUnderData) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/recipe/stick.json", "a");
    put("a/data/x/recipe/deep/er.json", "a");
    put("a/data/a/recipe/stick.json", "a");
    put("a/data/x/worldgen/biome/b.json", "a");
    put("a/data/x/tags/block/logs.json", "a");
    put("a/data/x/tags/worldgen/biome/hot.json", "a");
    put("a/data/x/structure/house.nbt", "a");
    put("a/data/x/recipe/stick.txt", "a");
    put("a/data/x/recipes/stick.json", "no such folder");
    put("a/data/x/recipe/Upper.json", "no identifier");
    put("a/data/X/recipe/stick.json", "no namespace");
    put("b/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"overlays\":{\"entries\":["
        "{\"directory\":\"o\",\"min_format\":121,\"max_format\":121}]}}");
    put("b/data/x/recipe/stick.json", "b");
    put("b/data/x/tags/block/logs.json", "b");
    put("b/o/data/x/tags/block/logs.json", "o");
    put("b/o/data/x/recipe/new.json", "o");
    put("a/data/minecraft/recipe/torch.json", "a");
    put("b/data/minecraft/recipe/stick.json", "b");
    const Resources all(look().those({"file/a", "vanilla", "file/b"}));
    // By the path, then the namespace (Identifier.compareTo). The jar's own files have their place among the packs'.
    EXPECT_EQ(view(all, "recipe"), (Strings{"x:deep/er = a", "x:new = o", "a:stick = a", "minecraft:stick = (jar) b",
                                            "x:stick = a b", "minecraft:torch = a (jar)"}));
    EXPECT_EQ(view(all, "worldgen/biome"), (Strings{"x:b = a"}));
    EXPECT_EQ(view(all, "tags/block"), (Strings{"x:logs = a o"}));
    EXPECT_EQ(view(all, "tags/worldgen/biome"), (Strings{"x:hot = a"}));
    EXPECT_EQ(view(all, "structure", ".nbt"), (Strings{"x:house = a"}));
    EXPECT_TRUE(view(all, "structure").empty());
    EXPECT_TRUE(view(all, "rec").empty());
    ASSERT_EQ(all.stack("x", "recipe/stick.json").size(), 2u);
    EXPECT_TRUE(all.stack("x", "recipe/none.json").empty());
    ASSERT_EQ(all.stack("minecraft", "recipe/chest.json").size(), 1u);
    std::string bytes, why;
    ASSERT_TRUE(all.read(all.stack("minecraft", "recipe/chest.json")[0], bytes, why)) << why;
    EXPECT_NE(bytes.find("\"result\":{\"id\":\"minecraft:chest\"}"), std::string::npos) << bytes;
    // Of a structure the jar has the name; what it holds is rows of the program.
    ASSERT_EQ(all.stack("minecraft", "structure/igloo/top.nbt").size(), 1u);
    EXPECT_FALSE(all.read(all.stack("minecraft", "structure/igloo/top.nbt")[0], bytes, why));
}

TEST_F(Packs, AFilterTakesWhatLiesBelowOfAnyKindTheJarsToo) {
    const auto filter = [](const char* path) {
        return "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":[{\"path\":\"" +
               std::string(path) + "\"}]}}";
    };
    put("low/pack.mcmeta", filter("^recipe/"));
    put("low/data/x/recipe/a.json", "low");
    put("low/data/x/tags/item/t.json", "low");
    put("mid/pack.mcmeta", kMeta);
    put("mid/data/x/tags/item/t.json", "mid");
    put("top/pack.mcmeta", filter("^tags/item/"));
    put("top/data/x/tags/item/t.json", "top");
    const Resources all(look().those({"file/low", "vanilla", "file/mid", "file/top"}));
    EXPECT_EQ(view(all, "recipe"), (Strings{"x:a = low"}));
    EXPECT_EQ(view(all, "tags/item"), (Strings{"x:t = top"}));
    EXPECT_TRUE(all.stack("minecraft", "tags/item/logs.json").empty());
    EXPECT_EQ(all.stack("minecraft", "tags/block/logs.json").size(), 1u);
    EXPECT_EQ(all.stack("minecraft", "recipe/stick.json").size(), 1u);  // (the lowest's filter lies under the jar's)
}

// Which kinds are to be read: those a pack has a file of, those a filter has taken one of the jar's from, and those whose files
// name a tag that holds something else now. Of all others the program's tables hold.
TEST_F(Packs, AKindIsReadWhereAPackTouchesIt) {
    const auto touched = [&](const Strings& on) {
        const Resources all(look().those(on));
        const Numbers numbers;
        Problems problems(all);
        const Compilation lines;
        const std::shared_ptr<const proto::Tags> tags = read_tags(&all, numbers, nullptr);
        const Reading r{all, numbers, problems, lines, nullptr, tags.get()};
        Strings out;
        for (const char* kind : {"advancement", "damage_type", "enchantment", "function", "loot_table", "recipe", "structure",
                                 "tags/block", "tags/item", "worldgen/biome", "worldgen/feature"})
            if (r.wants(kind)) out.push_back(kind);
        return out;
    };
    EXPECT_EQ(touched({"vanilla"}), (Strings{}));
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    put("a/data/x/enchantment/e.json", "{}");
    EXPECT_EQ(touched({"vanilla", "file/a"}), (Strings{"enchantment", "function"}));
    EXPECT_EQ(touched({"file/a"}), (Strings{"enchantment", "function"}));
    put("b/pack.mcmeta", kMeta);
    put("b/data/minecraft/recipe/stick.json", "{}");  // beneath the jar's: it says nothing, but nobody looks so closely
    EXPECT_EQ(touched({"file/b", "vanilla"}), (Strings{"recipe"}));
    // `#planks` is named by recipes (and by advancements that ask for one), and by no damage type.
    put("c/pack.mcmeta", kMeta);
    put("c/data/minecraft/tags/item/planks.json", "{\"values\":[]}");
    EXPECT_EQ(touched({"vanilla", "file/c"}), (Strings{"tags/item"}));  // (it adds nothing: they are the planks they were)
    put("c/data/minecraft/tags/item/planks.json", "{\"values\":[],\"replace\":true}");
    const Strings of_planks = touched({"vanilla", "file/c"});
    for (const char* kind : {"recipe", "tags/item"})
        EXPECT_NE(std::find(of_planks.begin(), of_planks.end(), kind), of_planks.end()) << kind;
    for (const char* kind : {"damage_type", "function", "tags/block", "worldgen/biome"})
        EXPECT_EQ(std::find(of_planks.begin(), of_planks.end(), kind), of_planks.end()) << kind;
    // A tree's feature names `#logs`, which is made of `#logs_that_burn`, and that of `#oak_logs`.
    put("d/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":[{\"path\":"
        "\"^(tags/block/oak_logs|structure/igloo/top)\"}]}}");
    const Strings of_logs = touched({"vanilla", "file/d"});
    for (const char* kind : {"structure", "tags/block", "worldgen/feature"})
        EXPECT_NE(std::find(of_logs.begin(), of_logs.end(), kind), of_logs.end()) << kind;
    for (const char* kind : {"damage_type", "tags/item"})
        EXPECT_EQ(std::find(of_logs.begin(), of_logs.end(), kind), of_logs.end()) << kind;
}

// Structures are listed and not opened: of each name the one above, but where that is the jar's, and what a filter takes of
// those.
TEST_F(Packs, StructuresAreFoundWhereTheyLie) {
    put("low/pack.mcmeta", kMeta);
    put("low/data/x/structure/house.nbt", "low");
    put("low/data/x/structure/deep/er.nbt", "low");
    put("low/data/minecraft/structure/igloo/top.nbt", "beneath the jar's");
    put("low/data/minecraft/structure/no/such.nbt", "low");
    put("top/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":[{\"path\":"
        "\"^structure/igloo/(middle|bottom)\"}]}}");
    put("top/data/x/structure/house.nbt", "top");
    put("top/data/minecraft/structure/igloo/bottom.nbt", "top");
    put("top/data/minecraft/structure/readme.txt", "none");
    const std::shared_ptr<const Library> library = read({"file/low", "vanilla", "file/top"});
    ASSERT_TRUE(library->templates);
    const std::shared_ptr<const server::Templates::Packs> all = source_of(library->templates);
    using Has = server::Templates::Packs::Has;
    std::vector<u8> bytes;
    std::string pack;
    const auto has = [&](std::string_view id) {
        bytes.clear(), pack.clear();
        const Has what = all->read(id, bytes, pack);
        return what == Has::kNone      ? "none"
               : what == Has::kBlocked ? "blocked"
                                       : pack + ": " + std::string(bytes.begin(), bytes.end());
    };
    EXPECT_EQ(has("x:house"), "file/top: top");
    EXPECT_EQ(has("x:deep/er"), "file/low: low");
    EXPECT_EQ(has("minecraft:no/such"), "file/low: low");
    EXPECT_EQ(has("minecraft:igloo/top"), "none");
    EXPECT_EQ(has("minecraft:igloo/middle"), "blocked");
    EXPECT_TRUE(all->took_away("minecraft:igloo/middle"));
    EXPECT_EQ(has("minecraft:igloo/bottom"), "file/top: top");
    EXPECT_EQ(has("x:none"), "none");
    EXPECT_EQ(all->length("x:house"), 3u);
    EXPECT_EQ(all->length("minecraft:igloo/top"), 0u);
    Strings names;
    all->each([&](std::string_view id) { names.emplace_back(id); });
    EXPECT_EQ(names, (Strings{"minecraft:igloo/bottom", "minecraft:no/such", "x:deep/er", "x:house"}));
    // It is read as it is when it is asked for; one that has gone meanwhile is there no more, and nor is the jar's in its place.
    put("top/data/x/structure/house.nbt", "another");
    EXPECT_EQ(has("x:house"), "file/top: another");
    fs::remove(place.folder + "/top/data/minecraft/structure/igloo/bottom.nbt");
    EXPECT_EQ(has("minecraft:igloo/bottom"), "blocked");
    // No pack touches any: nobody asks.
    EXPECT_FALSE(read({"vanilla"})->templates);
    EXPECT_FALSE(source_of(nullptr));
}

TEST(PackKinds, WhichFolderAPathIsOf) {
    std::string folder;
    When when{};
    bool read = false;
    EXPECT_TRUE(kind_of("function/a/b.mcfunction", &folder, &when, &read));
    EXPECT_EQ(folder, "function");
    EXPECT_TRUE(when == When::kReload && read);
    EXPECT_TRUE(kind_of("worldgen/biome/a/b.json", &folder, &when, &read));
    EXPECT_EQ(folder, "worldgen/biome");
    EXPECT_EQ(when, When::kOnce);
    EXPECT_TRUE(kind_of("tags/worldgen/biome/a/b.json", &folder, &when, &read));
    EXPECT_EQ(folder, "tags/worldgen/biome");
    EXPECT_TRUE(when == When::kReload && read);
    EXPECT_TRUE(kind_of("tags/function/tick.json", &folder, &when, &read) && read);
    for (const char* none : {"function/a.json", "recipes/a.json", "worldgen/a.json", "tags/a.json", "recipe.json", "recipe/.txt",
                             "", "structure/a.json", "tags/blocks/a.json", "tags/worldgen/a.json"})
        EXPECT_FALSE(kind_of(none)) << none;
}

// ---------------------------------------------------------------------------- what is read of it

TEST_F(Packs, TheOneAboveIsTheOneThatIsRead) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/both.mcfunction", "say a");
    put("a/data/x/function/deep/er.mcfunction", "say deep");
    put("a/data/x/function/not.txt", "say no");
    put("a/data/x/Function/not.mcfunction", "say no");
    put("a/data/x/function/Bad.mcfunction", "say no");
    put("a/data/x/tags/function/t.json", "{\"values\":[\"x:both\"]}");
    put("b/pack.mcmeta", kMeta);
    put("b/data/x/function/both.mcfunction", "say b");
    put("b/data/x/tags/function/t.json", "{\"values\":[\"x:deep/er\"]}");
    std::shared_ptr<const Library> l = read({"vanilla", "file/a", "file/b"});
    ASSERT_EQ(l->functions->all.size(), 2u);
    EXPECT_EQ(lines(l, "x:both"), (Strings{"say b"}));
    EXPECT_EQ(lines(l, "x:deep/er"), (Strings{"say deep"}));
    ASSERT_NE(l->function_tag("x:t"), nullptr);  // a tag is what all of them say of it
    EXPECT_EQ(l->function_tag("x:t")->functions, (std::vector<u32>{0, 1}));
    l = read({"file/b", "vanilla", "file/a"});
    EXPECT_EQ(lines(l, "x:both"), (Strings{"say a"}));
    EXPECT_EQ(l->function_tag("x:t")->functions, (std::vector<u32>{1, 0}));
    put("b/data/x/tags/function/t.json", "{\"values\":[],\"replace\":true}");
    EXPECT_TRUE(read({"file/a", "file/b"})->function_tag("x:t")->functions.empty());
    put("b/data/x/tags/function/t.json", "{\"values\":[1]}");  // one that is wrong takes nothing of the others away
    EXPECT_EQ(read({"file/a", "file/b"})->function_tag("x:t")->functions.size(), 1u);
}

TEST_F(Packs, OverlaysLieOverThePackAndAFilterOverThoseBelow) {
    put("a/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"overlays\":{\"entries\":["
        "{\"directory\":\"low\",\"min_format\":121,\"max_format\":121},{\"directory\":\"high\",\"min_format\":121,\"max_format\":"
        "121},"
        "{\"directory\":\"other\",\"min_format\":88,\"max_format\":88}]}}");
    put("a/data/x/function/f.mcfunction", "say pack");
    put("a/data/x/function/g.mcfunction", "say pack");
    put("a/low/data/x/function/f.mcfunction", "say low");
    put("a/low/data/x/function/g.mcfunction", "say low");
    put("a/high/data/x/function/f.mcfunction", "say high");
    put("a/high/data/y/function/h.mcfunction", "say high");
    put("a/other/data/x/function/f.mcfunction", "say other");
    std::shared_ptr<const Library> l = read({"file/a"});
    EXPECT_EQ(lines(l, "x:f"), (Strings{"say high"}));
    EXPECT_EQ(lines(l, "x:g"), (Strings{"say low"}));
    EXPECT_EQ(lines(l, "y:h"), (Strings{"say high"}));
    put("b/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},"
        "\"filter\":{\"block\":[{\"namespace\":\"^x$\",\"path\":\"function/[fg]\\\\.\"}]}}");
    put("b/data/x/function/g.mcfunction", "say b");
    l = read({"file/a", "file/b"});
    EXPECT_EQ(lines(l, "x:f"), (Strings{"(none)"}));
    EXPECT_EQ(lines(l, "x:g"), (Strings{"say b"}));  // its own is not meant
    EXPECT_EQ(lines(l, "y:h"), (Strings{"say high"}));
    EXPECT_EQ(lines(read({"file/b", "file/a"}), "x:f"), (Strings{"say high"}));  // nor what lies over it
}

// An overlay that is the pack itself is the pack once; and one whose tag file is of nothing has a tag of nothing.
TEST_F(Packs, AnOverlayOfItselfAndAnEmptyTag) {
    put("a/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"overlays\":{\"entries\":["
        "{\"directory\":\".\",\"min_format\":121,\"max_format\":121}]}}");
    put("a/data/x/function/f.mcfunction", "say pack");
    put("a/data/x/tags/function/t.json", "{\"values\":[\"x:f\",\"#x:empty\"]}");
    put("a/data/x/tags/function/empty.json", "");
    const std::shared_ptr<const Library> l = read({"file/a"});
    EXPECT_EQ(l->functions->all.size(), 1u);
    EXPECT_EQ(lines(l, "x:f"), (Strings{"say pack"}));
    ASSERT_TRUE(l->function_tag("x:t") && l->function_tag("x:empty"));
    EXPECT_EQ(l->function_tag("x:t")->functions, (std::vector<u32>{0}));
    EXPECT_TRUE(l->function_tag("x:empty")->functions.empty());
}

const std::string kAlways = "{\"type\":\"minecraft:random_chance\",\"chance\":1.0}";

// A file of a registry is one of them, never a list - which what somebody types may be, of the item modifiers and the slot
// sources (LootItemFunctions.TYPED_CODEC, SlotSources.TYPED_CODEC).
TEST_F(Packs, AListIsNoFileOfARegistry) {
    put("a/pack.mcmeta", kMeta);
    const std::pair<const char*, std::string> each[] = {
        {"item_modifier", "{\"type\":\"minecraft:set_count\",\"count\":1}"},
        {"slot_source", "{\"type\":\"minecraft:empty\"}"},
        {"predicate", kAlways},
    };
    for (const auto& [folder, one] : each) {
        const std::string file = std::string("a/data/x/") + folder + "/m.json";
        u32 broken = 0;
        put(file, one);
        read({"file/a"}, &broken);
        EXPECT_EQ(broken, 0u) << folder;
        put(file, "[" + one + "]");
        read({"file/a"}, &broken);
        EXPECT_EQ(broken, 1u) << folder;
        put(file, one);
    }
    const std::shared_ptr<const Library> l = read({"file/a"});
    EXPECT_TRUE(l->loot->modifiers.named("x:m") && l->loot->slot_sources.named("x:m") && predicate(l, "x:m"));
}

// Everything a loot table is made of is read; and what one of them names is there, or nothing of it is taken.
TEST_F(Packs, WhatLootNamesHasToBeThere) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/context_int_provider/n.json", "3");
    put("a/data/x/context_float_provider/f.json", "0.5");
    put("a/data/x/loot_table/t.json",
        "{\"pools\":[{\"rolls\":\"x:n\",\"entries\":[{\"type\":\"minecraft:loot_table\",\"value\":\"x:other\"}]}]}");
    u32 broken = 0;
    read({"file/a"}, &broken);
    EXPECT_EQ(broken, 1u);  // (there is no x:other)
    put("a/data/x/loot_table/other.json", "{}");
    std::shared_ptr<const Library> l = read({"file/a"}, &broken);
    EXPECT_EQ(broken, 0u);
    EXPECT_TRUE(table(l, "x:t") && l->loot->ints.named("x:n") && l->loot->floats.named("x:f"));
    EXPECT_FALSE(l->loot->floats.named("x:n"));
    put("a/data/x/loot_table/other.json",
        "{\"pools\":[{\"rolls\":1,\"entries\":[{\"type\":\"minecraft:loot_table\",\"value\":\"x:t\"}]}]}");
    read({"file/a"}, &broken);
    EXPECT_EQ(broken, 1u);  // (it comes back to itself)
}

// A line of a function may name what the same packs hold: it is read against the library that is being made. What nobody has is
// no line, and nor is what a filter has taken away.
TEST_F(Packs, AFunctionNamesWhatItsPackHolds) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/loot_table/mine.json", "{}");
    put("a/data/x/predicate/mine.json", kAlways);
    put("a/data/x/context_int_provider/mine.json", "3");
    put("a/data/x/function/table.mcfunction", "loot spawn ~ ~ ~ loot x:mine");
    put("a/data/x/function/predicate.mcfunction", "execute if predicate x:mine");
    put("a/data/x/function/number.mcfunction", "compute x:mine");
    put("a/data/x/function/jar.mcfunction",
        "loot spawn ~ ~ ~ loot minecraft:gameplay/fishing\nexecute if predicate tool/can_shear");
    put("a/data/x/function/nobody.mcfunction", "loot spawn ~ ~ ~ loot x:nobodys");
    const auto with = [&](const Strings& on) {
        const Resources all(look().those(on));
        u32 broken = 0;
        return read_library(&all,
                            {2,
                             [](cmd::Registry& r) {
                                 const cmd::Handler run = [](cmd::Invocation&) { return 1; };
                                 r.add("loot spawn <pos:vec3> loot <table:loot_table>", cmd::kGamemasters, run);
                                 r.add("execute if predicate <predicate:loot_predicate>", cmd::kGamemasters, run);
                                 r.add("compute <number:int_provider>", cmd::kGamemasters, run);
                             }},
                            1, broken);
    };
    std::shared_ptr<const Library> l = with({"vanilla", "file/a"});
    for (const char* there : {"x:table", "x:predicate", "x:number", "x:jar"}) EXPECT_TRUE(l->function(there)) << there;
    EXPECT_FALSE(l->function("x:nobody"));
    put("b/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":["
        "{\"path\":\"^loot_table/gameplay/fishing.json\"}]}}");
    l = with({"vanilla", "file/a", "file/b"});
    EXPECT_TRUE(l->function("x:table"));
    EXPECT_FALSE(l->function("x:jar"));
}

// The jar has predicates, numbers and loot tables of its own: a pack's of that name counts where it lies over them, and a filter
// over them takes them away - for whoever asks for one by its name, for the names that are offered, for the tables that change.
TEST_F(Packs, WhatTheJarHasOfItsOwnLiesWhereItsPackDoes) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/minecraft/predicate/tool/can_shear.json", kAlways);
    put("a/data/minecraft/predicate/mine.json", kAlways);
    put("a/data/minecraft/loot_table/blocks/stone.json", "{}");
    std::shared_ptr<const Library> l = read({"vanilla", "file/a"});
    EXPECT_TRUE(predicate(l, "minecraft:tool/can_shear") && table(l, "minecraft:blocks/stone"));
    l = read({"file/a", "vanilla"});
    EXPECT_FALSE(predicate(l, "minecraft:tool/can_shear"));
    EXPECT_FALSE(table(l, "minecraft:blocks/stone"));
    EXPECT_TRUE(named_loot_table(l.get(), "minecraft:blocks/stone"));  // (the jar's, that is)
    EXPECT_TRUE(l->loot->tables_changed.empty());
    EXPECT_TRUE(predicate(l, "minecraft:mine"));
    EXPECT_FALSE(l->loot->modifiers.touched);

    const auto filter = [&](const std::string& paths) {
        put("b/pack.mcmeta",
            "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":[" + paths + "]}}");
    };
    filter("{\"path\":\"^context_int_provider/brewing\"},{\"path\":\"^loot_table/blocks/stone.json\"}");
    u32 broken = 0;
    l = read({"vanilla", "file/a", "file/b"}, &broken);
    EXPECT_EQ(broken, 0u);
    EXPECT_TRUE(predicate(l, "minecraft:tool/can_shear"));
    EXPECT_FALSE(loot_name_there(l.get(), LootRegistry::kInt, "minecraft:brewing/uses_default"));
    EXPECT_TRUE(loot_name_there(l.get(), LootRegistry::kFloat, "minecraft:brewing/speed_default"));
    EXPECT_FALSE(loot_name_there(l.get(), LootRegistry::kTable, "minecraft:blocks/stone"));
    EXPECT_TRUE(loot_name_there(nullptr, LootRegistry::kTable, "minecraft:blocks/stone"));
    EXPECT_FALSE(named_loot_table(l.get(), "minecraft:blocks/stone"));
    EXPECT_TRUE(drawn_loot_table(l.get(), "minecraft:blocks/stone").pools.empty());  // (what the game draws from)
    EXPECT_FALSE(drawn_loot_table(l.get(), "minecraft:blocks/dirt").pools.empty());
    EXPECT_FALSE(named_number(l.get(), "minecraft:brewing/uses_default", true));
    ASSERT_EQ(l->loot->tables_changed.size(), jar_table_count());
    EXPECT_TRUE(l->loot->tables_changed[jar_table_named("minecraft:blocks/stone")]);
    EXPECT_FALSE(l->loot->tables_changed[jar_table_named("minecraft:blocks/dirt")]);
    const auto offered = [&](LootRegistry which, std::string_view name) {
        u32 times = 0;
        each_loot_name(l.get(), which, [&](std::string_view id) { times += id == name; });
        return times;
    };
    EXPECT_EQ(offered(LootRegistry::kTable, "minecraft:blocks/stone"), 0u);
    EXPECT_EQ(offered(LootRegistry::kTable, "minecraft:blocks/dirt"), 1u);
    EXPECT_EQ(offered(LootRegistry::kPredicate, "minecraft:tool/can_shear"), 1u);  // (the pack's and the jar's are one name)
    EXPECT_EQ(offered(LootRegistry::kPredicate, "minecraft:mine"), 1u);

    // What tables of the jar's still name is not taken away for nothing: the packs are not taken - unless another is there.
    filter("{\"path\":\"^predicate/tool\"}");
    l = read({"vanilla", "file/a", "file/b"}, &broken);
    EXPECT_EQ(broken, 1u);
    EXPECT_FALSE(named_condition(l.get(), "minecraft:tool/can_silk_touch"));
    EXPECT_TRUE(predicate(l, "minecraft:mine"));
    for (const char* name : {"can_shear", "can_silk_touch"})
        put(std::string("b/data/minecraft/predicate/tool/") + name + ".json", kAlways);
    l = read({"vanilla", "file/a", "file/b"}, &broken);
    EXPECT_EQ(broken, 0u);
    EXPECT_TRUE(named_condition(l.get(), "minecraft:tool/can_silk_touch"));  // (a pack's own are not meant by its filter)
}

// ---------------------------------------------------------------------------- the start

// A world that is being made has the features that its packs ask for, of those there are here; any other the ones it was made
// with, and the packs that hold them are on whatever the world says of them.
TEST_F(Packs, AWorldHasTheFeaturesItWasMadeWith) {
    put("asks/pack.mcmeta",
        "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},"
        "\"features\":{\"enabled\":[\"trade_rebalance\"]}}");
    Repository all = look();
    const std::string flag = "minecraft:trade_rebalance";
    configure(all, {{"vanilla", "trade_rebalance", "minecart_improvements"}, {}}, false, true);
    EXPECT_EQ(all.selected, (Strings{"vanilla", "trade_rebalance", "file/asks"}));
    EXPECT_EQ(all.features, Strings{flag});
    const Config made = all.config();
    configure(all, made, false);
    EXPECT_EQ(all.config(), made);
    // The pack alone, where nobody has the feature on: vanilla takes it for a world that is made.
    configure(all, {{"vanilla"}, {"trade_rebalance"}}, false, true);
    EXPECT_EQ(all.selected, (Strings{"vanilla", "file/asks"}));
    EXPECT_EQ(all.features, Strings{flag});
    // One that is made without has no way to it, and one that has it none away from it: it is held by the pack of a world, or
    // else by the feature's own.
    configure(all, {{"vanilla", "trade_rebalance", "file/asks"}, {}}, false);
    EXPECT_EQ(all.selected, Strings{"vanilla"});
    EXPECT_TRUE(all.features.empty());
    configure(all,
              {{"vanilla"}, {"file/asks", "trade_rebalance"}, {"minecraft:vanilla", flag, "minecraft:minecart_improvements"}},
              false);
    EXPECT_EQ(all.selected, (Strings{"vanilla", "trade_rebalance"}));
    EXPECT_EQ(all.features, Strings{flag});
    configure(all, {{"vanilla"}, {}, {flag}}, true);  // --safeMode
    EXPECT_EQ(all.selected, (Strings{"vanilla", "trade_rebalance"}));

    EXPECT_FALSE(only_own(all.those(all.selected)));
    const Resources files(all.those(all.selected));
    EXPECT_TRUE(files.touched("villager_trade"));
    EXPECT_FALSE(files.touched("recipe"));
    std::string text, why;
    const auto stack = files.stack("minecraft", "tags/villager_trade/armorer/level_3.json");
    ASSERT_EQ(stack.size(), 2u);
    ASSERT_TRUE(files.read(stack.back(), text, why)) << why;
    EXPECT_EQ(text,
              "{\"replace\":true,\"values\":[\"minecraft:armorer/3/lava_bucket_emerald\",\"minecraft:armorer/3/emerald_shield\","
              "\"minecraft:armorer/3/emerald_bell\"]}");
}

// Which are on is known before the world is opened: from its world.json, from the level.dat of one that is vanilla's, or, where
// there is no world, from the settings - and what they hold is there then.
TEST_F(Packs, WhichAreOnIsKnownAheadOfTheWorld) {
    for (const char* name : {"a", "b"}) {
        put(std::string(name) + "/pack.mcmeta", kMeta);
        put(std::string(name) + "/data/x/worldgen/noise/" + name + ".json", R"({"base_amplitude":0.5,"base_octave":-3})");
    }
    Settings s;
    s.level_name = dir.path;
    s.initial_enabled_packs = "file/b, vanilla";
    s.initial_disabled_packs = "file/a";
    std::string err;
    {
        WorldInfo world;
        ASSERT_TRUE(find_packs(s, world, err)) << err;
        EXPECT_EQ(world.kept.packs, (Config{{"file/b", "vanilla"},
                                            {"file/a", "minecart_improvements", "redstone_experiments", "trade_rebalance"}}));
        ASSERT_TRUE(world.packs.resources);
        EXPECT_EQ(view(*world.packs.resources, "worldgen/noise"), (Strings{R"(x:b = {"base_amplitude":0.5,"base_octave":-3})"}));
        EXPECT_TRUE(world.dir.empty());  // nothing of the world has been opened
        EXPECT_TRUE(read_packs(world, nullptr, err)) << err;
        EXPECT_TRUE(world.packs.library && !world.packs.resources);
    }
    std::ofstream(dir.path + "/level.dat", std::ios::binary) << [] {
        // {Data:{DataPacks:{Enabled:["vanilla","file/a"],Disabled:["file/b"]}}}, a named root, in one stored block of a gzip.
        const auto str = [](std::string_view t) { return std::string{'\0', static_cast<char>(t.size())} + std::string(t); };
        const std::string lists = '\x09' + str("Enabled") + std::string("\x08\0\0\0\x02", 5) + str("vanilla") + str("file/a") +
                                  '\x09' + str("Disabled") + std::string("\x08\0\0\0\x01", 5) + str("file/b");
        const std::string tag =
            '\x0a' + str("") + '\x0a' + str("Data") + '\x0a' + str("DataPacks") + lists + std::string(3, '\0');
        const u32 n = static_cast<u32>(tag.size()), crc = world::crc32_of({reinterpret_cast<const u8*>(tag.data()), tag.size()});
        std::string out("\x1f\x8b\x08\0\0\0\0\0\0\xff\x01", 11);
        for (const u32 v : {n, ~n}) out += {static_cast<char>(v), static_cast<char>(v >> 8)};
        out += tag;
        for (const u32 v : {crc, n})
            out += {static_cast<char>(v), static_cast<char>(v >> 8), static_cast<char>(v >> 16), static_cast<char>(v >> 24)};
        return out;
    }();
    WorldInfo of_vanilla;
    ASSERT_TRUE(find_packs(s, of_vanilla, err)) << err;
    EXPECT_EQ(of_vanilla.kept.packs.enabled, (Strings{"vanilla", "file/a"}));
    std::ofstream(dir.path + "/world.json") << "{\"data_packs\":{\"enabled\":[\"file/a\",\"vanilla\"],\"disabled\":[]}}";
    WorldInfo of_ours;
    ASSERT_TRUE(find_packs(s, of_ours, err)) << err;
    EXPECT_EQ(of_ours.kept.packs.enabled, (Strings{"file/a", "vanilla", "file/b"}));  // (b is in neither list: it is new)
    s.safe_mode = true;
    WorldInfo safe;
    ASSERT_TRUE(find_packs(s, safe, err)) << err;
    EXPECT_EQ(safe.kept.packs, Config{});
    // With no pack on but the program's own nothing is laid over anything, and there is a library of nothing.
    EXPECT_FALSE(safe.packs.resources);
    EXPECT_TRUE(read_packs(safe, nullptr, err)) << err;
    ASSERT_TRUE(safe.packs.library);
    EXPECT_EQ(safe.packs.library->version, 1u);
    EXPECT_TRUE(safe.packs.library->functions->all.empty() && !safe.packs.library->loot->tables.touched);
}

// A file that says which packs are off, and cannot be read, is no world without one: the server does not start - or every pack
// would be on again, and would be written so.
TEST_F(Packs, AWorldWhoseFileIsBrokenIsNotOpened) {
    put("off/pack.mcmeta", kMeta);
    Settings s;
    s.level_name = dir.path;
    const auto refused = [&](const std::string& name, const std::string& text) {
        std::ofstream(dir.path + "/" + name, std::ios::binary) << text;
        WorldInfo world;
        std::string err;
        const bool found = find_packs(s, world, err);
        fs::remove_all(dir.path + "/" + name);
        return found ? std::string() : err;
    };
    for (const char* text : {"", "{", "{\"data_packs\":null}", "{\"data_packs\":{}}", "{\"data_packs\":{\"enabled\":[]}}",
                             "{\"data_packs\":{\"enabled\":[],\"disabled\":[1]}}"})
        EXPECT_NE(refused("world.json", text).find("world.json"), std::string::npos) << text;
    EXPECT_EQ(refused("world.json", "{\"seed\":1}"), "");  // (from before there were any)
    EXPECT_NE(refused("level.dat", "no gzip").find("level.dat"), std::string::npos);
    // ...nor one that is there and is no file, or cannot be opened.
    fs::create_directories(dir.path + "/world.json");
    WorldInfo world;
    std::string err;
    EXPECT_FALSE(find_packs(s, world, err));
    EXPECT_NE(err.find("world.json"), std::string::npos) << err;
    // (A link is followed: the world is where somebody has put it.)
    fs::remove_all(dir.path + "/world.json");
    std::ofstream(dir.path + "/kept.json") << "{\"data_packs\":{\"enabled\":[\"vanilla\"],\"disabled\":[\"file/off\"]}}";
    std::error_code ec;
    fs::create_symlink(dir.path + "/kept.json", dir.path + "/world.json", ec);
    if (ec) return;
    WorldInfo linked;
    ASSERT_TRUE(find_packs(s, linked, err)) << err;
    EXPECT_FALSE(linked.packs.repository->on("file/off"));
}

// A pack that asks for more than is done for any is left out, and what the others hold is there.
TEST_F(Packs, APackThatIsTooMuchIsRefusedAndTheOthersAreRead) {
    const std::string never = "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121},\"filter\":{\"block\":[" +
                              [] {
                                  std::string blocks;
                                  for (u32 i = 0; i < 20; ++i)
                                      blocks += std::string(i ? "," : "") + "{\"path\":\"(.*)*(.*)*(.*)*x\"}";
                                  return blocks;
                              }() +
                              "]}}";
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    put("z/pack.mcmeta", never);
    put("z/data/x/function/g.mcfunction", "say z");
    // (A thousandth of what there is for a reading: the test is not to last as long as a server lets one.)
    std::vector<Pack> packs = look().those({"vanilla", "file/a", "file/z"});
    constexpr std::array<u64, 3> kLittle = {1 << 20, 1 << 20, 20'000'000};
    const Resources all(packs, nullptr, nullptr, kLittle);
    u32 broken = 0;
    EXPECT_EQ(read_library(&all, {}, 1, broken), nullptr);
    EXPECT_TRUE(all.may().over());
    EXPECT_EQ(all.refused().id, "file/z");
    EXPECT_LE(all.may().taken(Allowance::kSteps), kLittle[Allowance::kSteps]);
    packs.pop_back();
    const Resources rest(packs, nullptr, nullptr, kLittle);
    const std::shared_ptr<const Library> l = read_library(&rest, {}, 1, broken);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(lines(l, "x:f"), (Strings{"say a"}));
}

// A pack that is there and is left out whole - it is more than is read of any, or cannot be read at all - may be more than the
// world can do without: what a world is made of, and what it has given a number to. The server does not start then. One that
// somebody has taken out is gone, as in vanilla.
TEST_F(Packs, AWorldDoesNotGoOnWithoutWhatIsThereAndCannotBeRead) {
    Settings s;
    s.level_name = dir.path;
    std::string err;
    const auto world_of = [&](const std::string& enabled, const std::string& registries = "{}") {
        std::ofstream(dir.path + "/world.json") << "{\"data_packs\":{\"enabled\":[\"vanilla\"" << enabled
                                                << "],\"disabled\":[]},\"registries\":" << registries << "}";
    };
    const auto starts = [&] {
        WorldInfo world;
        err.clear();
        return find_packs(s, world, err) && read_packs(world, nullptr, err);
    };
    const std::string biome = "p/data/x/worldgen/biome/marsh.json", sharp = "p/data/x/enchantment/sharp.json",
                      in_overlay = "p/later/data/x/dimension/moon.json";
    const auto gone = [&](const std::string& path) { fs::remove(place.folder + "/" + path); };

    // More than is read: sixteen mebibytes of one table are all that is kept of any.
    put("p/pack.mcmeta", kMeta);
    put("p/data/x/loot_table/large.json", std::string(PackFiles::kMostFile, ' '));
    world_of(",\"file/p\"");
    EXPECT_TRUE(starts()) << err;
    put(biome, "{}");
    EXPECT_FALSE(starts());
    EXPECT_NE(err.find("data/x/worldgen/biome/marsh.json"), std::string::npos) << err;
    EXPECT_NE(err.find("copy the world first"), std::string::npos) << err;
    s.safe_mode = true;
    EXPECT_TRUE(starts()) << err;
    s.safe_mode = false;
    gone(biome);
    put(in_overlay, "{}");
    EXPECT_FALSE(starts());
    EXPECT_NE(err.find("later/data/x/dimension/moon.json"), std::string::npos) << err;
    gone(in_overlay);
    put(sharp, "{}");
    EXPECT_TRUE(starts()) << err;  // (it is nothing to this world)
    world_of(",\"file/p\"", "{\"minecraft:enchantment\":{\"jar\":" + std::to_string(proto::reg::enchantment::kCount) +
                                ",\"names\":[\"x:sharp\"]}}");
    EXPECT_FALSE(starts());
    EXPECT_NE(err.find("x:sharp"), std::string::npos) << err;
    gone("p/data/x/loot_table/large.json");
    EXPECT_TRUE(starts()) << err;

    // No pack.mcmeta that can be read: by the names of its files it is looked through all the same.
    put("p/pack.mcmeta", "{");
    EXPECT_FALSE(starts());
    EXPECT_NE(err.find("x:sharp"), std::string::npos) << err;
    gone(sharp);
    put("p/data/x/function/f.mcfunction", "say hi");
    EXPECT_TRUE(starts()) << err;
    fs::remove_all(place.folder + "/p");
    EXPECT_TRUE(starts()) << err;

    // An archive that is none: nobody can say what it holds. One that the world never had on is left out, as in vanilla.
    put("a.zip", "no archive");
    EXPECT_TRUE(starts()) << err;
    world_of(",\"file/a.zip\"");
    EXPECT_FALSE(starts());
    EXPECT_NE(err.find("cannot be told"), std::string::npos) << err;
    fs::remove(place.folder + "/a.zip");
    EXPECT_TRUE(starts()) << err;
}

// What is read once and is wrong is left out as the server starts, with all that names it - and has its number, for what the
// world has of it stays.
TEST_F(Packs, WhatIsWrongOfWhatIsReadOnceIsThereAndIsNothing) {
    namespace reg = proto::reg;
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/test_environment/good.json", "{\"type\":\"weather\",\"weather\":\"rain\"}");
    put("a/data/x/test_environment/wrong.json", "{\"type\":\"weather\",\"weather\":\"frogs\"}");
    put("a/data/x/test_environment/names_it.json", "{\"type\":\"all_of\",\"definitions\":[\"x:wrong\"]}");
    Settings s;
    s.level_name = dir.path;
    std::string err;
    WorldInfo world;
    const std::vector<TestInstance> before(all_tests().begin(), all_tests().end());
    ASSERT_TRUE(find_packs(s, world, err) && read_packs(world, nullptr, err)) << err;
    set_tests(before);  // (which are the program's)
    const reg::Registry& all = reg::registries[reg::test_environment::kRegistry];
    EXPECT_EQ(all.count, all.jar + 3);
    EXPECT_NE(reg::find(all, "x:good"), reg::kGone);
    for (const char* wrong : {"x:wrong", "x:names_it"}) {
        EXPECT_EQ(reg::find(all, wrong), reg::kGone) << wrong;
        EXPECT_NE(reg::find_carried(all, wrong), reg::kGone) << wrong;
    }
}

// A pack of a person's size is a small part of what there is: five thousand functions of twenty lines, tags of thousands.
TEST_F(Packs, APackOfAPersonsSizeIsFarBelowTheLimits) {
    put("a/pack.mcmeta", kMeta);
    std::string text, tag;
    for (u32 i = 0; i < 20; ++i) text += "scoreboard players add #n n " + std::to_string(i) + "\n";
    for (u32 i = 0; i < 1000; ++i) {
        const std::string name = "f" + std::to_string(i);
        put("a/data/x/function/" + name + ".mcfunction", text);
        tag += std::string(i ? "," : "") + "\"x:" + name + "\"";
    }
    for (const char* name : {"one", "two", "three"})
        put(std::string("a/data/x/tags/function/") + name + ".json", "{\"values\":[" + tag + "]}");
    const Resources all(look().those({"file/a"}));
    u32 broken = 0;
    const std::shared_ptr<const Library> l = read_library(&all, {}, 1, broken);
    ASSERT_NE(l, nullptr);
    EXPECT_EQ(l->functions->all.size(), 1000u);
    for (const Allowance::Of what : {Allowance::kRead, Allowance::kKept, Allowance::kSteps})
        EXPECT_LT(all.may().taken(what), Allowance::kMost[what] / 50) << what;
}

// ---------------------------------------------------------------------------- the keeper

namespace {

// The hub's end and three games' of the mail.
struct Desk {
    static constexpr u32 kOwners = 4;
    Mail mail{kOwners};
    base::Workers io;
    std::unique_ptr<Keeper> keeper;
    static constexpr u32 kAll = ((1u << kOwners) - 1) & ~1u;

    explicit Desk(const Opened& opened, const Config& kept = {}, u32 threads = 0) : io(threads) {
        keeper = std::make_unique<Keeper>(opened, kept, io, mail.box(kHub));
    }
    void ask(u32 game, PackRequest::What what, u32 id, const std::string& name = {}) {
        auto r = std::make_unique<PackRequest>();
        r->what = what, r->id = id, r->name = name;
        r->description = {8, 0, 4, 'm', 'i', 'n', 'e'};  // ("mine", a string's tag)
        keeper->ask(game, std::move(r));
    }
    void pass(u32 there = kAll) {
        io.poll();
        keeper->tend(there);
        io.poll();
        keeper->tend(there);
        mail.box(kHub).flush();
    }
    std::vector<std::unique_ptr<PackWord>> read(u32 game) {
        std::vector<std::unique_ptr<PackWord>> out;
        mail.box(game).read(kHub, Mail::kEverything, [&](MailKind kind, std::span<const u8>, std::unique_ptr<Parcel>& parcel) {
            ASSERT_EQ(kind, MailKind::kPacks);
            out.emplace_back(static_cast<PackWord*>(parcel.release()));
        });
        return out;
    }
};
constexpr u32 kOver = owner_of_dimension(kOverworldDimension);

}  // namespace

// What a worker has made of the packs is nothing until the game that runs functions says that it is in force for all: what is on,
// and what the world keeps of that, is said behind it. And what was before it is held until the last has let go of it.
TEST_F(Packs, ALibraryIsWhatItIsWhenItIsInForce) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    std::shared_ptr<const Library> first = read({"file/a"});
    const std::weak_ptr<const Library> old = first;
    Desk desk({all, nullptr, std::move(first), place, 2, nullptr, false}, all->config());
    put("b/pack.mcmeta", kMeta);
    put("b/data/x/function/f.mcfunction", "say b");
    desk.ask(2, PackRequest::kReload, 7);
    desk.pass();
    {
        const auto got = desk.read(kOver);
        ASSERT_EQ(got.size(), 1u);
        ASSERT_TRUE(got[0]->library && got[0]->repository);
        EXPECT_EQ(got[0]->library->version, 2u);
        EXPECT_EQ(lines(got[0]->library, "x:f"), (Strings{"say b"}));
        EXPECT_EQ(got[0]->repository->selected, (Strings{"vanilla", "file/a", "file/b"}));
        EXPECT_EQ(got[0]->answers, 0u);
    }
    desk.ask(3, PackRequest::kDisable, 4, "file/a");  // (it waits for this one)
    desk.pass();
    for (const u32 game : {2u, 3u, kOver}) EXPECT_TRUE(desk.read(game).empty()) << game;
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla", "file/a"}));
    desk.keeper->taken(3, {2, PackTaken::kLetGo});        // (heard ahead of the one that has put it in force)
    desk.keeper->taken(2, {2, PackTaken::kInForce});      // (which is another's to say,
    desk.keeper->taken(kOver, {3, PackTaken::kInForce});  // and of that one)
    desk.pass();
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla", "file/a"}));
    desk.keeper->taken(kOver, {2, PackTaken::kInForce});
    desk.pass();
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla", "file/a", "file/b"}));
    for (const u32 game : {2u, 3u}) {
        const auto got = desk.read(game);
        ASSERT_EQ(got.size(), 1u) << game;
        ASSERT_TRUE(got[0]->repository && !got[0]->library);
        EXPECT_EQ(got[0]->repository->selected, (Strings{"vanilla", "file/a", "file/b"}));
        EXPECT_EQ(got[0]->answers, game == 2 ? 7u : 0u);
        EXPECT_EQ(got[0]->outcome, PackWord::kDone);
    }
    // The next one that was asked for is read behind it, and is the third.
    {
        const auto got = desk.read(kOver);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0]->library->version, 3u);
        EXPECT_EQ(got[0]->repository->selected, (Strings{"vanilla", "file/b"}));
    }
    EXPECT_FALSE(old.expired());
    desk.keeper->taken(kOver, {2, PackTaken::kLetGo});
    desk.pass();
    EXPECT_FALSE(old.expired());
    desk.pass(Desk::kAll & ~(1u << 2));  // (one that has stopped is not waited for)
    EXPECT_TRUE(old.expired());
}

// One that was put in force as the server was told to stop is what the world is kept with, though nobody is told of it any more.
TEST_F(Packs, WhatIsInForceIsKeptThoughTheServerStops) {
    put("a/pack.mcmeta", kMeta);
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    Desk desk({all, nullptr, read({"file/a"}), place, 2, nullptr, false}, all->config());
    desk.ask(2, PackRequest::kDisable, 1, "file/a");
    desk.pass();
    ASSERT_EQ(desk.read(kOver).size(), 1u);
    desk.keeper->stop();
    desk.keeper->taken(kOver, {2, PackTaken::kInForce});
    desk.pass();
    EXPECT_TRUE(desk.read(2).empty());
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla"}));
    desk.keeper->finish();
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla"}));
}

// The other games do not stand, or the workers: what was read is thrown away, whoever asked is told, and all is as it was.
TEST_F(Packs, ALibraryThatCannotBePutInForceIsNone) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    Desk desk({all, nullptr, read({"file/a"}), place, 2, nullptr, false}, all->config());
    desk.ask(2, PackRequest::kDisable, 1, "file/a");
    desk.ask(kOver, PackRequest::kReload, 5);
    desk.pass();
    ASSERT_EQ(desk.read(kOver).size(), 1u);
    desk.keeper->taken(kOver, {2, PackTaken::kRefused});
    desk.pass();
    {
        const auto got = desk.read(2);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0]->answers, 1u);
        EXPECT_EQ(got[0]->outcome, PackWord::kFailed);
        EXPECT_FALSE(got[0]->repository || got[0]->library);
    }
    EXPECT_TRUE(desk.read(3).empty());
    EXPECT_EQ(desk.keeper->config().enabled, (Strings{"vanilla", "file/a"}));
    // Whoever puts one in force and has asked for it knows what came of it. What was looked at is told all the same.
    {
        const auto got = desk.read(kOver);
        ASSERT_EQ(got.size(), 1u);
        EXPECT_EQ(got[0]->answers, 5u);
        EXPECT_TRUE(got[0]->library->function("x:f"));
    }
    put("c/pack.mcmeta", kMeta);
    desk.keeper->taken(kOver, {2, PackTaken::kRefused});
    desk.pass();
    for (const u32 game : {2u, 3u, kOver}) {
        const auto got = desk.read(game);
        ASSERT_EQ(got.size(), 1u) << game;
        ASSERT_TRUE(got[0]->repository && !got[0]->library);
        EXPECT_EQ(got[0]->repository->selected, (Strings{"vanilla", "file/a"}));
        EXPECT_EQ(got[0]->answers, 0u);
    }
}

TEST_F(Packs, WhereOneCannotBeReadWhatThereWasStays) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    Desk desk({all, nullptr, read({"file/a"}), place, 2, nullptr, false}, all->config());
    put("a/data/x/predicate/p.json", "{");
    desk.ask(kOver, PackRequest::kReload, 1);
    desk.pass();
    const auto got = desk.read(kOver);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0]->outcome, PackWord::kFailed);
    EXPECT_EQ(got[0]->library, nullptr);
    EXPECT_EQ(got[0]->answers, 1u);
}

// The last pack that is switched off takes all it held along.
TEST_F(Packs, WithoutAPackThereIsNothing) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/f.mcfunction", "say a");
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    Desk desk({all, nullptr, read({"file/a"}), place, 2, nullptr, false}, all->config());
    desk.ask(kOver, PackRequest::kDisable, 1, "file/a");
    desk.pass();
    const auto got = desk.read(kOver);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0]->outcome, PackWord::kDone);
    ASSERT_TRUE(got[0]->library);
    EXPECT_EQ(got[0]->library->version, 2u);
    EXPECT_FALSE(got[0]->library->function("x:f"));
    EXPECT_EQ(got[0]->repository->selected, (Strings{"vanilla"}));
}

// function-permission-level is what the lines are read with, and what whoever reads one of them later goes by.
TEST_F(Packs, ALibraryKnowsWhatItsLinesMayDo) {
    put("a/pack.mcmeta", kMeta);
    put("a/data/x/function/all.mcfunction", "for_all");
    put("a/data/x/function/masters.mcfunction", "for_masters");
    put("a/data/x/function/owners.mcfunction", "for_owners");
    const Resources all(look().those({"file/a"}));
    const auto with = [&](u8 level) {
        u32 broken = 0;
        return read_library(&all,
                            {level,
                             [](cmd::Registry& r) {
                                 const cmd::Handler run = [](cmd::Invocation&) { return 1; };
                                 r.add("for_all", cmd::kAll, run);
                                 r.add("for_masters", cmd::kGamemasters, run);
                                 r.add("for_owners", cmd::kOwners, run);
                             }},
                            1, broken);
    };
    for (const auto& [level, functions] : {std::pair<u8, usize>{1, 1}, {2, 2}, {4, 3}}) {
        const std::shared_ptr<const Library> l = with(level);
        EXPECT_EQ(l->functions->level, level);
        EXPECT_EQ(l->functions->all.size(), functions) << u32{level};
    }
}

// A world that is only read has its packs, and none is made in it - nor the folder they would lie in.
TEST_F(Packs, NothingIsMadeInAWorldThatIsOnlyRead) {
    place.writes = false;
    EXPECT_EQ(look().available.size(), 4u);
    EXPECT_FALSE(fs::exists(place.folder));
    put("a/pack.mcmeta", kMeta);
    EXPECT_NE(look().pack("file/a"), nullptr);
    Desk desk({nullptr, nullptr, nullptr, place, 2, nullptr, false});
    desk.ask(2, PackRequest::kCreate, 1, "mine");
    desk.pass();
    const auto got = desk.read(2);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0]->outcome, PackWord::kFailed);
    EXPECT_FALSE(fs::exists(place.folder + "/mine"));
}

TEST_F(Packs, LookingAndMakingOne) {
    look();  // (which makes the folder they lie in, as the start of a server does)
    Desk desk({nullptr, nullptr, nullptr, place, 2, nullptr, false});
    desk.ask(2, PackRequest::kCreate, 1, "mine");
    desk.pass();
    auto got = desk.read(2);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0]->outcome, PackWord::kDone);
    EXPECT_TRUE(desk.read(3).empty());
    EXPECT_TRUE(fs::is_directory(place.folder + "/mine/data"));
    desk.ask(2, PackRequest::kCreate, 2, "mine");
    desk.ask(3, PackRequest::kLook, 1);
    desk.pass();
    desk.pass();
    got = desk.read(2);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0]->outcome, PackWord::kExists);
    ASSERT_TRUE(got[1]->repository);  // what there is is told to every game
    EXPECT_NE(got[1]->repository->pack("file/mine"), nullptr);
    EXPECT_FALSE(got[1]->repository->on("file/mine"));
    EXPECT_EQ(got[1]->answers, 0u);
    EXPECT_EQ(desk.read(3)[0]->answers, 1u);
}

// Whoever asks for nothing is told when what was asked before is done: a player's lines that wait have come with it from the game
// that asked.
TEST_F(Packs, WhoeverWaitsIsToldBehindWhatWasAskedBefore) {
    put("a/pack.mcmeta", kMeta);
    auto all = std::make_shared<Repository>(look());
    configure(*all, {}, false);
    Desk desk({all, nullptr, read({"file/a"}), place, 2, nullptr, false}, all->config());
    desk.ask(2, PackRequest::kReload, 1);
    desk.ask(3, PackRequest::kWait, 1);
    desk.ask(3, PackRequest::kLook, 2);
    desk.pass();
    ASSERT_TRUE(desk.read(3).empty());  // no answer yet: the library is not in force
    desk.keeper->taken(kOver, {2, PackTaken::kInForce});
    desk.pass();
    const auto got = desk.read(3);
    ASSERT_GE(got.size(), 2u);
    EXPECT_EQ(got[0]->answers, 0u);  // (what is on)
    EXPECT_EQ(got[1]->answers, 1u);
    desk.pass();
    desk.ask(2, PackRequest::kWait, 9);  // ...at once, where there is nothing before it
    desk.pass();
    bool answered = false;
    for (const auto& word : desk.read(2)) answered |= word->answers == 9;
    EXPECT_TRUE(answered);
}

// With one worker for what is long a reading has a thread of its own, and with several it is one of theirs; either way whoever
// stops the server does not wait for its end, and nothing of it is handed out any more.
TEST_F(Packs, AStopWaitsForNoReading) {
    put("a/pack.mcmeta", kMeta);
    std::string text;
    for (u32 i = 0; i < 200'000; ++i) text += "say a\n";
    for (u32 i = 0; i < 20; ++i) put("a/data/x/function/f" + std::to_string(i) + ".mcfunction", text);
    for (const u32 threads : {2u, 4u}) {
        static std::atomic<u32> lines_read;
        lines_read = 0;
        auto all = std::make_shared<Repository>(look());
        configure(*all, {}, false);
        Desk desk({all, nullptr, std::make_shared<const Library>(), place, 2,
                   [](cmd::Registry& r) {
                       r.add("say <message:message>", cmd::kGamemasters, [](cmd::Invocation&) { return 1; });
                       lines_read = 1;
                   }},
                  all->config(), threads);
        desk.ask(2, PackRequest::kReload, 1);
        desk.keeper->tend(Desk::kAll);
        desk.io.kick();
        while (lines_read == 0) std::this_thread::yield();  // it is at the first of four million lines
        // (What a game has to write meanwhile is not behind it.)
        std::atomic<bool> written{false};
        desk.io.submit_long(
            {[](base::Task& t) { *static_cast<std::atomic<bool>*>(t.data) = true; }, nullptr, nullptr, &written, 0, 0, 0, 0}, 2);
        desk.io.kick();
        while (!written) std::this_thread::yield();
        desk.keeper->stop();
        desk.keeper->finish();
        desk.pass();
        EXPECT_TRUE(desk.read(2).empty() && desk.read(kOver).empty());
        EXPECT_EQ(desk.keeper->config().enabled, all->config().enabled);
        desk.io.drain();
    }
}
