// SPDX-License-Identifier: GPL-3.0-or-later
// `block_transformer/`: BlockTransformer.DIRECT_CODEC, a list of one to two hundred transforms.
#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <string>

#include "proto/gen/current.hpp"
#include "proto/registries.hpp"
#include "server/packs/block_transformer.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace {
constexpr std::string_view kFolder = "block_transformer";

// `said`: where what a client is told of it is written.
bool read_transform(const Reading& r, Record::Both at, std::string& why, BlockTransform& out, base::ByteBuf* said) {
    static constexpr std::string_view kParticles[] = {"none", "scrape", "wax_on", "wax_off"};
    static constexpr u16 kLevelEvents[] = {0, 3005, 3003, 3004};  // LevelEvent: PARTICLES_SCRAPE and its like
    static constexpr std::string_view kStrategies[] = {"clicked_face", "from_middle"},
                                      kTypes[] = {"single_block", "copper_chest"};
    static constexpr std::string_view kFaces[] = {"down", "up", "north", "south", "west", "east"};
    Record in(r, at.json, at.tag, why, said);
    read_state_provider(r, in, "block_state_provider", why, out.provider);
    out.sound.number = proto::gen::sound::kIntentionallyEmpty;
    if (in.has("sound")) out.sound = in.sound("sound");
    out.level_event = kLevelEvents[in.one_of_or("particle", kParticles, 0)];
    if (in.has("disallowed_faces"))
        for (const Record::Both& face : in.elements("disallowed_faces")) {
            const auto* const its = std::ranges::find(kFaces, yyjson_is_str(face.json) ? text_of(face.json) : std::string_view());
            if (its == std::end(kFaces))
                in.no("Unknown element name in disallowed_faces");
            else
                out.disallowed |= static_cast<u8>(1u << (its - kFaces));
        }
    out.loot = in.id_or("loot", "");
    out.at_face = in.one_of_or("drop_strategy", kStrategies, 1) == 0;
    out.from_neighbors = in.flag_or("update_from_neighbors", true);
    out.copper_chest = in.one_of_or("transform_type", kTypes, 0) == 1;
    out.consume = in.flag_or("consume_on_use", true);
    out.item_damage = in.whole_or("item_damage_per_use", 0, 0);
    return in.good();
}
}  // namespace

std::shared_ptr<const BlockTransformers> read_transformers(const Reading& r, bool jars) {
    constexpr usize kMost = 200;
    auto made = std::make_shared<BlockTransformers>();
    made->all.resize(proto::reg::block_transformer::count());
    usize next = 0;
    r.each(kFolder, [&](const Element& e, std::string& why) {
        const usize place = jars ? next++ : r.numbers.find(kFolder, e.id);
        const usize many = yyjson_is_arr(e.json) ? yyjson_arr_size(e.json) : 0;
        if (many < 1 || many > kMost)
            return why = yyjson_is_arr(e.json) ? "List has to have from 1 to 200 elements" : "Not a json array", false;
        auto its = std::make_shared<BlockTransformers::One>();
        std::vector<nbt::Tag> tags;
        for (const nbt::Tag t : e.tag.elements()) tags.push_back(t);
        if (e.said)
            nbt::Writer(*e.said).root(nbt::kList), nbt::Writer(*e.said).begin_list(nbt::kCompound, static_cast<u32>(many));
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(e.json, i, n, one) {
            if (!r.files.may().keep(sizeof(BlockTransform)) ||
                !read_transform(r, {one, i < tags.size() ? tags[i] : nbt::Tag{}}, why, its->emplace_back(), e.said))
                return false;
        }
        made->all.at(place) = std::move(its);
        return true;
    });
    return made;
}
void read_transformers(const Reading& r, Once& out) {
    // (One of the jar's may name a state provider that a pack has changed.)
    if (r.wants(kFolder) || r.wants("worldgen/block_state_provider")) out.start.transformers = read_transformers(r, false);
}

std::shared_ptr<const BlockTransformers> with_tags(std::shared_ptr<const BlockTransformers> of, const proto::Tags& tags,
                                                   Allowance* may) {
    std::shared_ptr<BlockTransformers> made;
    for (usize i = 0; i < of->all.size(); ++i) {
        if (!of->all[i]) continue;
        auto its = std::make_shared<BlockTransformers::One>(*of->all[i]);
        bool other = false;
        for (BlockTransform& t : *its) other |= t.provider.with(tags, may);
        if (!other) continue;
        if (!made) made = std::make_shared<BlockTransformers>(*of);
        made->all[i] = std::move(its);
    }
    return made ? std::shared_ptr<const BlockTransformers>(std::move(made)) : of;
}

}  // namespace server::packs
