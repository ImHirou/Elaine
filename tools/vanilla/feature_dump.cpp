// SPDX-License-Identifier: GPL-3.0-or-later
// feature_dump <seed> <out> [--only <file>] [--structures], the steps to take on stdin: chunks of the overworld made
// and decorated by src/worldgen in an order it is given - for tools/vanilla/feature_probe.py, which
// takes the order a vanilla server decorated its chunks in out of the server's flight recording and
// holds what comes of the same order here against what the server saved.
//
//   T x z    the chunk's terrain is made (the `terrain` status)
//   F x z    it is decorated (`features`): the eight around it must have their terrain
//   L x z    the server had begun to light it: from here on, how light it is at a block in it or
//            beside it was its light engine's answer, which no order says (the blocks whose
//            making asks are written down)
//
// --only <file>: of the features of the biomes, only the ones named there (a line each) are placed.
// "B x z" (with --structures): the server read that chunk back from its file before it decorated it - its
// references to the starts of one structure are in the order of a set made of the saved list.
// --structures: the world has the structures src/worldgen makes (tools/vanilla/structure_probe.py), and
// two steps more - "S x z", "R x z": the chunk got as far as its starts, or as what it refers to, and
// no further. Beside <out> then lies <out>.structures: "WGSTRUD0", u32 chunks; of each chunk that was
// named in a step i32 x, z; u32 n and n of {str name; u32 bytes; the start as NbtIo writes a tag}; u32 n
// and n of {str name; u32 k; i64 chunk[k]}: what it refers to, by structure, in the order a decoration
// walks them; u32 n and n of {u32 bytes; the tag}: its entities. (str: u32 length, the bytes.)
// --pack <folder or archive>, any number of them: the world of a server that has those data packs on.
// WORLDGEN_PACK=<folder>: with that data pack, read as the server reads it (feature_probe.py pack).
// feature_dump --ported: every feature of a biome by name, and whether src/worldgen places it.
//
// The file, little-endian: "FEATDMP2", i64 seed, u32 chunks, u64 far reads, refused writes, marks
// and ticks beyond the nine chunks, blocks set outside the world's height, block updates of a class
// that has no rule (worldgen/shape.hpp); of each chunk
//   i32 x, z; u8 decorated
//   u32 packed bytes; the blocks, deflated (raw): u16 state[sections * 4096], by section and in it y << 8 | z << 4 | x
//   i32 height[4][256]            WORLD_SURFACE, OCEAN_FLOOR, MOTION_BLOCKING, MOTION_BLOCKING_NO_LEAVES: the
//                                 first free y of a column, by x + z * 16
//   u32 marks; u32 mark[marks]    section << 12 | x | y << 4 | z << 8, by section, in the order of marking
//   u32 n; n of {u32 type; i32 x, y, z, delay, priority}    the scheduled ticks of blocks (type: a block's id)
//   u32 n; the same of fluids (type: a fluid's id)
//   u32 n; n of {i32 x, y, z; u32 bytes; the tag}            block entities: a nameless compound, or nothing
//   u32 n; n of {i32 x, y, z}     blocks whose making asked for light the order does not say
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/live.hpp"
#include "nbt/nbt.hpp"
#include "packs_of.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/tag_tables.hpp"
#include "server/packs/tags.hpp"
#include "world/gen_chunk.hpp"
#include "world/region.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"

using namespace worldgen;

namespace {

template <class T>
void put(std::vector<u8>& out, const T* values, usize count) {
    const u8* bytes = reinterpret_cast<const u8*>(values);
    out.insert(out.end(), bytes, bytes + count * sizeof(T));  // (x86-64: the bytes are little-endian as they lie)
}
template <class T>
void put(std::vector<u8>& out, T value) {
    put(out, &value, 1);
}

using At = std::pair<i32, i32>;

void put_ticks(std::vector<u8>& out, const world::GenChunk& c, const std::vector<world::SavedTick>& ticks, i32 min_y) {
    put(out, static_cast<u32>(ticks.size()));
    for (const world::SavedTick& t : ticks) {
        put(out, t.type);
        const i32 fields[5] = {c.x * 16 + t.x, static_cast<i32>(t.y) + min_y, c.z * 16 + t.z, t.delay, t.priority};
        put(out, fields, 5);
    }
}

// The program's tables with what a data pack says of a world, as the server has them from its start on (server/packs/start.cpp:
// read_once), for as long as this runs. False: the pack is wrong somewhere, which is said.
bool with_pack(const char* folder) {
    using namespace server::packs;
    static base::LiveRows names;
    static base::LiveTables tables;
    static Once made;
    static std::shared_ptr<const base::LiveRows> of_tags;
    std::vector<Pack> on(2);
    on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
    on[1].id = "file/probe", on[1].path = folder;
    static const Resources files(std::move(on));
    KeptNumbers kept;
    std::string err;
    if (!make_numbers(&files, kept, &takes_entries, names, err)) return std::fprintf(stderr, "%s\n", err.c_str()), false;
    tables.apply(names.patches());
    const Numbers numbers;
    const Compilation lines;
    made.tags = read_tags(&files, numbers, nullptr);
    Problems problems(files);
    read_kinds(Reading{files, numbers, problems, lines, nullptr, made.tags.get()}, made);
    for (const Problems::Wrong& w : problems.all())
        std::fprintf(stderr, "%s %s: %s\n", w.folder.c_str(), w.id.c_str(), w.what.c_str());
    tables.apply(made.rows.patches());
    of_tags = tables_of(made.tags.get(), nullptr);
    if (of_tags) tables.apply(of_tags->patches());
    return problems.none();
}

// The probes know what is vanilla's by its path alone.
std::string_view path_of(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : id; }

}  // namespace

int main(int argc, char** argv) {
    const PacksOf packs(argc, argv);
    if (argc == 2 && std::strcmp(argv[1], "--ported") == 0) {
        for (u32 i = 0; i < ft::kNamedPlaced; ++i) {
            const std::string_view name = path_of(ft::kPlacedNames[i]);
            std::printf("%.*s %d\n", static_cast<int>(name.size()), name.data(), ft::kPlaced[i].ported ? 1 : 0);
        }
        return 0;
    }
    bool structures = false;
    if (argc > 3 && std::strcmp(argv[argc - 1], "--structures") == 0) {
        structures = true;
        --argc;
    }
    if (argc != 3 && !(argc == 5 && std::strcmp(argv[3], "--only") == 0)) {
        std::fprintf(
            stderr,
            "usage: %s <seed> <out> [--only <file of names>] [--structures]   (steps on stdin: \"T x z\", \"F x z\", \"L x z\")\n"
            "       %s --ported\n",
            argv[0], argv[0]);
        return 2;
    }
    if (const char* pack = std::getenv("WORLDGEN_PACK"); pack && !with_pack(pack)) return 1;
    const i64 seed = std::strtoll(argv[1], nullptr, 10);
    std::set<std::string> names;  // (none: all of them)
    if (argc == 5) {
        std::FILE* f = std::fopen(argv[4], "r");
        if (!f) {
            std::fprintf(stderr, "cannot read %s\n", argv[4]);
            return 1;
        }
        for (char line[256]; std::fgets(line, sizeof line, f);) {
            std::string name(line);
            while (!name.empty() && (name.back() == '\n' || name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (!name.empty()) names.insert(name);
        }
        std::fclose(f);
        std::set<std::string> found_names;
        for (const u16 placed : ft::kStepRows)
            if (std::string name(path_of(ft::kPlacedNames[placed])); names.count(name)) found_names.insert(std::move(name));
        const usize found = found_names.size();
        if (found != names.size()) {
            std::fprintf(stderr, "%s names %zu features, %zu of them features of a biome\n", argv[4], names.size(), found);
            return 1;
        }
    }

    // WORLDGEN_PRESET=nether|end: that dimension's generator (the overworld's without it).
    u32 preset = settings::preset::kOverworld;
    if (const char* name = std::getenv("WORLDGEN_PRESET"); name && (preset = preset_named(name)) == ~0u) {
        std::fprintf(stderr, "WORLDGEN_PRESET=%s: no such preset\n", name);
        return 2;
    }
    NoiseGenerator generator(seed,
                             !structures   ? base::Bits()
                             : packs.any() ? with_those_of_packs(ported_structures())
                                           : base::Bits(~u64{0}),
                             preset);
    std::vector<u8> only;
    if (!names.empty())
        for (const u16 placed : generator.world().generation().features->slots())
            only.push_back(names.count(std::string(path_of(ft::kPlacedNames[placed]))) != 0);
    const i32 min_y = generator.world().level_min_y();
    const u32 sections = generator.world().level_sections();
    // What starts in a square of chunks, made when a chunk within reach of it is first named.
    std::map<At, std::unique_ptr<world::GenStarts>> squares;
    const auto around_of = [&](i32 x, i32 z) {
        world::GenAround around;
        if (!generator.has_starts()) return around;
        around.sx0 = (x - world::kStartsReach) >> world::kStartsShift;
        around.sz0 = (z - world::kStartsReach) >> world::kStartsShift;
        for (i32 sz = around.sz0; sz <= (z + world::kStartsReach) >> world::kStartsShift; ++sz)
            for (i32 sx = around.sx0; sx <= (x + world::kStartsReach) >> world::kStartsShift; ++sx) {
                auto& square = squares[{sx, sz}];
                if (!square) square.reset(generator.make_starts(sx, sz));
                around.squares[(sx - around.sx0) + (sz - around.sz0) * 3] = square.get();
            }
        return around;
    };
    std::set<At> started, referenced, read_back;
    References references;
    const auto work = std::make_unique<RegionWork>();
    FeatureWork feature_work;
    std::map<At, std::unique_ptr<world::GenChunk>> chunks;
    std::set<At> lighting;
    std::map<At, std::vector<Pos>> tainted;
    Region::Counts counts;
    char what;
    for (int x, z; std::scanf(" %c %d %d", &what, &x, &z) == 3;) {
        if (what == 'S' && structures) {
            started.insert({x, z});
        } else if (what == 'R' && structures) {
            referenced.insert({x, z});
        } else if (what == 'B' && structures) {
            read_back.insert({x, z});
        } else if (what == 'T') {
            auto& chunk = chunks[{x, z}];
            if (chunk) continue;
            chunk = std::make_unique<world::GenChunk>();
            generator.make_base(x, z, around_of(x, z), *chunk);
            referenced.insert({x, z});
        } else if (what == 'L') {
            lighting.insert({x, z});
        } else if (what == 'F') {
            world::GenChunk* nine[9];
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx) {
                    const auto near = chunks.find({x + dx, z + dz});
                    if (near == chunks.end()) {
                        std::fprintf(stderr, "chunk %d, %d is decorated before %d, %d has its terrain\n", x, z, x + dx, z + dz);
                        return 1;
                    }
                    nine[(dx + 1) + (dz + 1) * 3] = near->second.get();
                }
            if (nine[4]->decorated) {
                std::fprintf(stderr, "chunk %d, %d is decorated twice\n", x, z);
                return 1;
            }
            Region region(*work, generator.world(), nine, x - 1, z - 1, 3, 3);
            // A server's light before a chunk is lit: bright (docs/architecture.md, "Features").
            std::vector<Pos> asked;
            region.set_brightness(15, &asked);
            region.begin(x, z);
            Decorator decorator(region, feature_work);
            if (!only.empty()) decorator.set_only(only);
            if (generator.has_starts()) {
                references.collect(around_of(x, z), x, z, read_back.count({x, z}) != 0);
                decorator.set_starts(&references);
            }
            decorator.decorate();
            region.commit();
            const Region::Counts& c = region.counts();
            counts.far_reads += c.far_reads;
            counts.refused_writes += c.refused_writes;
            counts.far_marks += c.far_marks;
            counts.far_ticks += c.far_ticks;
            counts.outside_height += c.outside_height;
            counts.unported_shapes += c.unported_shapes;
            counts.far_entities += c.far_entities;
            if (c.stopped)
                std::fprintf(stderr, "%llu features of chunk %d, %d came to no end\n", static_cast<unsigned long long>(c.stopped),
                             x, z);
            for (const Pos& p : asked) {
                const i32 cx = p.x >> 4, cz = p.z >> 4;
                bool lit = false;
                for (i32 dz = -1; dz <= 1; ++dz)
                    for (i32 dx = -1; dx <= 1; ++dx) lit |= lighting.count({cx + dx, cz + dz}) != 0;
                if (lit) tainted[{cx, cz}].push_back(p);
            }
        } else {
            std::fprintf(stderr, "a step of the kind '%c'\n", what);
            return 1;
        }
    }

    std::vector<u8> out, packed;
    out.insert(out.end(), {'F', 'E', 'A', 'T', 'D', 'M', 'P', '2'});
    put(out, seed);
    put(out, static_cast<u32>(chunks.size()));
    const u64 counted[6] = {counts.far_reads, counts.refused_writes, counts.far_marks,
                            counts.far_ticks, counts.outside_height, counts.unported_shapes};
    put(out, counted, 6);
    std::vector<u16> blocks(usize{sections} * 4096);
    namespace hm = world::heightmap;
    for (const auto& [at, chunk] : chunks) {
        const world::GenChunk& c = *chunk;
        const i32 place[2] = {c.x, c.z};
        put(out, place, 2);
        put(out, static_cast<u8>(c.decorated));
        for (u32 s = 0; s < sections; ++s)
            for (u32 b = 0; b < 4096; ++b) blocks[usize{s} * 4096 + b] = static_cast<u16>(c.sections[s].get(b));
        world::deflate_bytes({reinterpret_cast<const u8*>(blocks.data()), blocks.size() * 2}, packed);
        put(out, static_cast<u32>(packed.size()));
        put(out, packed.data(), packed.size());
        for (const u32 map : {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves})
            for (u32 column = 0; column < 256; ++column) put(out, static_cast<i32>(c.height[map][column] + min_y));
        std::vector<u32> marks = c.marks;
        std::stable_sort(marks.begin(), marks.end(), [](u32 a, u32 b) { return a >> 12 < b >> 12; });
        put(out, static_cast<u32>(marks.size()));
        put(out, marks.data(), marks.size());
        put_ticks(out, c, c.block_ticks, min_y);
        put_ticks(out, c, c.fluid_ticks, min_y);
        put(out, static_cast<u32>(c.block_entities.size()));
        for (const world::GenBlockEntity& e : c.block_entities) {
            const i32 where[3] = {c.x * 16 + static_cast<i32>(e.at & 15), static_cast<i32>(e.at >> 8) + min_y,
                                  c.z * 16 + static_cast<i32>(e.at >> 4 & 15)};
            put(out, where, 3);
            put(out, e.len);
            put(out, c.tags.data() + e.tag, e.len);
        }
        const auto taints = tainted.find(at);
        put(out, static_cast<u32>(taints == tainted.end() ? 0 : taints->second.size()));
        if (taints != tainted.end())
            for (const Pos& p : taints->second) {
                const i32 where[3] = {p.x, p.y, p.z};
                put(out, where, 3);
            }
    }
    std::FILE* f = std::fopen(argv[2], "wb");
    if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0) {
        std::fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    if (!structures) return 0;
    if (counts.far_entities) {
        std::fprintf(stderr, "%llu entities were put beyond the nine chunks of a decoration\n",
                     static_cast<unsigned long long>(counts.far_entities));
        return 1;
    }

    // What the chunks say of structures.
    std::set<At> named = started;
    named.insert(referenced.begin(), referenced.end());
    out.clear();
    out.insert(out.end(), {'W', 'G', 'S', 'T', 'R', 'U', 'D', '0'});
    put(out, static_cast<u32>(named.size()));
    const auto put_str = [&](std::string_view text) {
        put(out, static_cast<u32>(text.size()));
        put(out, text.data(), text.size());
    };
    for (const At& at : named) {
        const i32 place[2] = {at.first, at.second};
        put(out, place, 2);
        const world::GenAround around = around_of(at.first, at.second);
        // Its starts, in the order of the registry.
        std::vector<std::pair<const Start*, const u8*>> here;
        if (const world::GenStarts* square = around.square_of(at.first, at.second)) {
            const Starts starts(*square);
            for (const Start& start : starts)
                if (start.cx == at.first && start.cz == at.second) here.push_back({&start, starts.base});
        }
        std::sort(here.begin(), here.end(), [](const auto& a, const auto& b) { return a.first->structure < b.first->structure; });
        put(out, static_cast<u32>(here.size()));
        for (const auto& [start, base] : here) {
            put_str(structure_name(start->structure));
            base::ByteBuf tag;
            nbt::Writer w(tag);
            w.root(nbt::kCompound, "");
            write_start_tag(w, *start, base);
            put(out, tag.len);
            put(out, tag.data, tag.len);
        }
        // What it refers to, if it got that far.
        u32 groups = 0;
        const usize groups_at = out.size();
        put(out, groups);
        if (referenced.count(at)) {
            references.collect(around, at.first, at.second, read_back.count(at) != 0);
            for (usize from = 0; from < references.list.size();) {
                usize to = from;
                while (to < references.list.size() &&
                       references.list[to].start->structure == references.list[from].start->structure)
                    ++to;
                put_str(structure_name(references.list[from].start->structure));
                put(out, static_cast<u32>(to - from));
                for (usize i = from; i < to; ++i)
                    put(out, pack_chunk(references.list[i].start->cx, references.list[i].start->cz));
                ++groups;
                from = to;
            }
            std::memcpy(out.data() + groups_at, &groups, 4);
        }
        // Its entities: each as NbtIo writes a tag (a root with a name of no length).
        const auto chunk = chunks.find(at);
        const u32 entities = chunk == chunks.end() ? 0 : chunk->second->entity_count;
        put(out, entities);
        const u8* p = entities ? chunk->second->entities.data() : nullptr;
        for (u32 e = 0; e < entities; ++e) {
            const u32 len = load_le<u32>(p);
            put(out, len + 2);
            put(out, p + 4, 1);
            put(out, static_cast<u16>(0));
            put(out, p + 5, len - 1);
            p += 4 + len;
        }
    }
    const std::string beside = std::string(argv[2]) + ".structures";
    f = std::fopen(beside.c_str(), "wb");
    if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0) {
        std::fprintf(stderr, "cannot write %s\n", beside.c_str());
        return 1;
    }
    return 0;
}
