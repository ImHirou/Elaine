// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/followed.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "proto/tags.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/of_the_start.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/resources.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace server::packs {

namespace {

constexpr std::string_view kFollowed[] = {"cow_variant", "pig_variant",  "chicken_variant",         "frog_variant",
                                          "cat_variant", "wolf_variant", "zombie_nautilus_variant", "sulfur_cube_archetype"};

bool followed(std::string_view folder) { return std::ranges::find(kFollowed, folder) != std::end(kFollowed); }

// Whether the start has kept the files of a kind: then the jar's alone are not what there is of it.
bool kept(std::string_view folder) {
    const std::string in = "/" + std::string(folder) + "/";
    return std::ranges::any_of(of_the_start().files, [&](const auto& f) {
        const usize space = f.first.find('/', std::string_view("data/").size());
        return space != std::string::npos && std::string_view(f.first).substr(space).starts_with(in);
    });
}

// These tags, and those that are gone with nothing in them: a file that was right as the server started may name one, and is
// asked for it alone (BiomeCheck, StructureCheck, `stack.is(archetype.items())`: proto::Tags::Use::kAsked).
std::shared_ptr<const proto::Tags> with_the_gone(const proto::Tags& tags) {
    const std::vector<std::string_view> registries = Numbers::registries();
    if (std::ranges::all_of(registries, [&](std::string_view r) { return tags.gone_of("minecraft:" + std::string(r)).empty(); }))
        return {std::shared_ptr<void>(), &tags};
    std::vector<proto::Tags::Registry> all = tags.all();
    for (const std::string_view name : registries) {
        const std::string key = "minecraft:" + std::string(name);
        const std::span<const proto::Tags::Tag> gone = tags.gone_of(key);
        if (gone.empty()) continue;
        auto its = std::ranges::find(all, key, &proto::Tags::Registry::key);
        if (its == all.end()) its = all.insert(all.end(), {key, {}});
        for (const proto::Tags::Tag& t : gone) its->tags.push_back({t.name, {}});
    }
    return std::make_shared<const proto::Tags>(std::move(all));
}

void read_again(const Resources& files, const proto::Tags& tags, base::LiveRows& out) {
    const proto::ThreadTags its(&tags);
    const Numbers numbers;
    const Compilation no_lines;
    Problems problems(files);
    Once made;
    made.again = true, made.sounds = of_the_start().sounds;
    const Reading r{files, numbers, problems, no_lines, nullptr, &tags};
    read_variants(r, made);
    read_archetypes(r, made);
    // (They were right as the server started, by other tags: there is more now of what each holds than there is room for.)
    if (problems.none() && !files.may().over())
        out.take_all(std::move(made.rows));
    else
        LOG_WARN(
            "What the data packs' tags hold is too much for what the server has read by them as it started: that stays as it is");
}

}  // namespace

PackFiles::Texts kept_to_follow(const Reading& r) {
    PackFiles::Texts out;
    const Resources& files = r.files;
    for (const std::string_view folder : kFollowed) {
        if (!r.wants(folder)) continue;
        files.each(folder, ".json", [&](const std::string&, std::span<const Resources::Resource> stack) {
            std::string text, why;
            if (files.read(stack.back(), text, why)) out.emplace_back(stack.back().file.path, std::move(text));
        });
    }
    return out;
}

void follow_rows(const proto::Tags& tags, base::LiveRows& out) {
    const proto::Tags& jars = proto::Tags::of_the_jar();
    const OfTheStart& start = of_the_start();
    const std::shared_ptr<const proto::Tags> all = with_the_gone(tags);
    // What the program has as rows of its own, where one of the tags that the jar's files name is not the jar's.
    {
        std::vector<Pack> only(1);
        only[0].id = kVanilla, only[0].source = Pack::kBuiltIn;
        const Resources files(std::move(only), [](std::string_view folder) { return followed(folder) && !kept(folder); });
        read_again(files, *all, out);
    }
    if (!start.files.empty() && start.tags.get() != &tags) read_again(Resources(start.files), *all, out);

    // Painting.create: "getTagOrEmpty(PaintingVariantTags.PLACEABLE)" - that one asks the tag, and has none where it is gone.
    constexpr std::string_view kPictures = "minecraft:painting_variant", kPlaceable = "minecraft:placeable";
    const proto::Tags::Tag* const now = tags.find(kPictures, kPlaceable);
    const proto::Tags::Tag* const was = (start.tags ? *start.tags : jars).find(kPictures, kPlaceable);
    if (now && was && now->members == was->members) return;
    namespace painting = proto::gen::painting;
    std::vector<painting::Variant> rows(painting::kVariants.begin(), painting::kVariants.end());
    for (painting::Variant& row : rows) row.placeable = false;
    for (const u32 number : now ? std::span<const u32>(now->members) : std::span<const u32>())
        if (number < rows.size()) rows[number].placeable = true;
    out.take(painting::kVariants, std::move(rows));
}

}  // namespace server::packs
