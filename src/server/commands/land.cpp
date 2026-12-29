// SPDX-License-Identifier: GPL-3.0-or-later
// What the commands of the land have in common (server/commands/land.hpp): places and whether their chunks are there, biomes by
// name, the game of another dimension, the names the server suggests.
#include "server/commands/land.hpp"

#include "text/text.hpp"
#include "worldgen/names.hpp"
#include "worldgen/structure.hpp"

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;

BlockPos Game::Land::source_block(const Invocation& in) {
    return {proto::floor_int(in.source.x), proto::floor_int(in.source.y), proto::floor_int(in.source.z)};
}

BlockPos Game::Land::block_named(const Invocation& in, std::string_view name) {
    return in.game.block_pos_of(in.source, in.value(name)->coords);
}

const char* Game::Land::not_loaded(Game& g, BlockPos at) {
    if (!g.world_.find(at.x >> 4, at.z >> 4)) return "argument.pos.unloaded";
    // Level.isInWorldBounds
    if (at.y < g.world_.min_y() || at.y > g.world_.max_y() || at.x < -30000000 || at.z < -30000000 || at.x >= 30000000 ||
        at.z >= 30000000)
        return "argument.pos.outofworld";
    return nullptr;
}

bool Game::Land::loaded_block(Invocation& in, std::string_view name, BlockPos& out) {
    out = block_named(in, name);
    if (const char* wrong = not_loaded(in.game, out)) return in.fail(Text::translatable(wrong));
    return true;
}

bool Game::Land::matches(Game& g, const cmd::BlockArg& filter, BlockPos at, world::BlockState state) {
    if (!filter.test(state)) return false;
    if (filter.nbt.empty()) return true;
    nbt::Doc want, has;
    base::ByteBuf saved;
    g.block_entity_at(at);
    return g.save_block_entity(at.x, at.y, at.z, saved) == Saved::kOk &&
           want.parse(filter.nbt, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           has.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           nbt::matches(want.root(), has.root(), true);
}

bool Game::Land::chunks_there(Game& g, i32 x0, i32 z0, i32 x1, i32 z1) {
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    // (The box is a command's, but it ends at the first chunk that is not there: no further than there are chunks.)
    for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx)
        for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz)
            if (!g.world_.find(cx, cz)) return false;
    return true;
}

void Game::Land::open_chunks(Game& g, i32 x0, i32 z0, i32 x1, i32 z1) {
    if (x0 > x1) std::swap(x0, x1);
    if (z0 > z1) std::swap(z0, z1);
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz)
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) g.world_.ticking(cx, cz);
    g.read_brought();
}

std::vector<u64> Game::Land::biomes_named(const cmd::Value& v) {
    std::vector<u64> out((world::biome_count() + 63) / 64);
    const auto add = [&](u32 biome) {
        if (biome < world::biome_count()) out[biome >> 6] |= u64{1} << (biome & 63);
    };
    if (v.flag) {
        std::vector<u16> members;
        cmd::tag_members("minecraft:worldgen/biome", v.text, members);
        for (const u16 biome : members) add(biome);
    } else {
        add(world::find_biome(v.text));
    }
    return out;
}

// The other half of in_game: that dimension's game does it on its own thread, while this one waits. The floor stays this one's
// until its line is done (InOneGo: Game::run_command), so nothing comes between two of these.
bool Game::Land::across(Game& g, u32 dimension, void (*what)(Game& there, void* with), void* with) {
    struct Asked {
        void (*what)(Game&, void*);
        void* with;
    } asked{what, with};
    return g.have(dimension, +[](Game& there, Asked& ask) { ask.what(there, ask.with); }, asked);
}

// SuggestionContext.suggestRegistryElements, ELEMENTS, and PlaceCommand.SUGGEST_TEMPLATES ("suggestResource(
// server.getStructureTemplateManager().listTemplates(), builder)").
void Game::Land::suggest(const cmd::Registry::Asked& asked, Templates& templates, std::vector<std::string>& out) {
    const auto offer = [&](std::string_view name) {
        if (cmd::suggests_resource(asked.typed, name)) out.emplace_back(name);
    };
    switch (asked.type) {
        case cmd::Type::kFeature:
            for (u32 i = 0; i < worldgen::named_feature_count(); ++i) offer(worldgen::named_feature(i));
            break;
        case cmd::Type::kTemplatePool:
            for (u32 i = 0; i < worldgen::pool_count(); ++i)
                if (const std::string_view name = worldgen::pool_name(i); !name.empty())
                    offer(name);  // (else: written out in a file)
            break;
        case cmd::Type::kStructureKey:
            for (u32 i = 0; i < worldgen::structure_count(); ++i) offer(worldgen::structure_name(i));
            break;
        case cmd::Type::kTemplate:
            for (std::string& name : templates.list())
                if (cmd::suggests_resource(asked.typed, name)) out.push_back(std::move(name));
            break;
        default: break;
    }
}

}  // namespace server
