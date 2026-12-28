// SPDX-License-Identifier: GPL-3.0-or-later
// World generation: what a chunk costs by stage, and how fast a view of a new world comes.
//
//   bench "gen stages"    a chunk of the overworld's terrain, step by step, then what is made of it: decoration, a finished
//                         chunk, light, its packet - milliseconds, cycles and instructions a chunk
//   bench "gen terrain"   the terrain of a chunk as the pipeline has it made, of each preset
//   bench "gen starts"    a square of starts
//   bench "gen view"      one player joins a new world with a view of 12, or of 10: the pipeline, the light and the frames
//                         behind a tick of 50 ms, with 1, 2, 3 ... worker threads
//   bench "gen flight"    players who fly apart, as fast as their chunks come
//   bench "gen hash"      no speed: a number of all that is in some thousand chunks, to hold a change to the code before it
//                         (GEN_THREADS=n, GEN_WIDE=chunks a side); run only when it is asked for
// --pack <a folder or a .zip>: the same of the worlds that this data pack makes (bench.cpp).
//
// Time is the CPU's (CLOCK_THREAD_CPUTIME_ID, or the process's), not the clock's, and where the kernel lets a process count
// them, cycles and instructions of its user space stand beside it. The instructions are the same on a machine that is busy with
// something else, to a thousandth. The cycles are not: who has the other thread of the core slows this one down, up to 1.8
// times (i5-9300H). So two builds are measured in turn, several times, and of each the least is taken.
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <time.h>
#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "bench.hpp"

#include "base/clock.hpp"
#include "base/platform.hpp"
#include "proto/frame.hpp"
#include "server/viewers.hpp"
#include "world/chunk_codec.hpp"
#include "world/dimension.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/carver.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/material.hpp"

namespace benchmark {

using namespace world;
using namespace worldgen;

namespace {

constexpr i64 kSeed = 20261204;  // (the load tests')

double cpu_seconds(clockid_t clock) {
    timespec ts;
    clock_gettime(clock, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

// Cycles and instructions of the calling thread in user space; nought where the kernel does not count for us.
class Counters {
  public:
    Counters() {
#if defined(__linux__)
        cycles_ = open(PERF_COUNT_HW_CPU_CYCLES, -1);
        instructions_ = open(PERF_COUNT_HW_INSTRUCTIONS, cycles_);
#endif
    }
    ~Counters() {
#if defined(__linux__)
        if (instructions_ >= 0) close(instructions_);
        if (cycles_ >= 0) close(cycles_);
#endif
    }
    Counters(const Counters&) = delete;
    Counters& operator=(const Counters&) = delete;
    void read(u64& cycles, u64& instructions) const {
        cycles = instructions = 0;
#if defined(__linux__)
        u64 v[3] = {};
        if (cycles_ >= 0 && ::read(cycles_, v, sizeof v) == static_cast<ssize_t>(sizeof v)) cycles = v[1], instructions = v[2];
#endif
    }

  private:
#if defined(__linux__)
    static int open(u64 what, int group) {
        perf_event_attr a{};
        a.size = sizeof a;
        a.type = PERF_TYPE_HARDWARE;
        a.config = what;
        a.exclude_kernel = 1;
        a.exclude_hv = 1;
        a.read_format = PERF_FORMAT_GROUP;
        return static_cast<int>(syscall(SYS_perf_event_open, &a, 0, -1, group, 0));
    }
    int cycles_ = -1, instructions_ = -1;
#endif
};

const Counters& counters() {
    static const Counters c;
    return c;
}

struct Cost {
    double seconds = 0;
    u64 cycles = 0, instructions = 0;
    u64 times = 0;

    template <class F>
    void of(F&& f) {
        u64 c0, i0, c1, i1;
        counters().read(c0, i0);
        const double t0 = cpu_seconds(CLOCK_THREAD_CPUTIME_ID);
        f();
        seconds += cpu_seconds(CLOCK_THREAD_CPUTIME_ID) - t0;
        counters().read(c1, i1);
        cycles += c1 - c0;
        instructions += i1 - i0;
        ++times;
    }
    // The least of several rounds, by cycles where they are counted.
    void least(const Cost& o) {
        if (times == 0 || (o.cycles ? o.cycles < cycles : o.seconds < seconds)) *this = o;
    }
    void print(const std::string& name, double units, const char* unit) const {
        std::printf("%-44s %9.3f ms %9.0f kcycles %9.0f kinstr  a %s\n", name.c_str(), seconds * 1e3 / units,
                    static_cast<double>(cycles) / units / 1e3, static_cast<double>(instructions) / units / 1e3, unit);
    }
};

struct At {
    i32 x, z;
};

// Where the stages are measured: chunks in squares of 4 x 4 - the pipeline makes its terrain in such - at places far apart: the
// world of a seed by the way it varies.
std::vector<At> places(i32 squares) {
    static constexpr At kCorners[] = {{0, 0},       {-100, 40},   {240, -360},  {-512, -512}, {900, 1300},
                                      {-2000, 700}, {3000, -200}, {-60, -4000}, {5000, 5000}, {-7000, 2600}};
    std::vector<At> out;
    for (i32 s = 0; s < squares; ++s) {
        const At corner = kCorners[static_cast<usize>(s) % std::size(kCorners)];
        for (i32 i = 0; i < 16; ++i)
            out.push_back({(corner.x >> 2) * 4 + (i & 3) + 4 * (s / static_cast<i32>(std::size(kCorners))),
                           (corner.z >> 2) * 4 + (i >> 2)});
    }
    return out;
}

// The steps of the `terrain` status, one by one, as NoiseGenerator::make_bases goes through them: by squares of 4 x 4 chunks,
// what is found out for all sixteen counted with the step that is for.
void terrain_steps() {
    if (!selected("gen stages")) return;
    const NoiseWorld world(kSeed);
    Sampler sampler(world.noises()), climate(world.noises()), uncached(world.noises(), false);
    const auto terrain = std::make_unique<Terrain>();
    const auto grid = std::make_unique<BiomeGrid>();
    const auto mask = std::make_unique<CarvingMask>();
    const auto area = std::make_unique<TerrainArea>();
    const auto columns = std::make_unique<BiomeColumns>();
    CarverArea carvers;
    std::vector<u16> own(world.level_sections() * 64);
    const std::vector<At> at = places(10);
    Cost biomes, context, fill, solid, mark, whole;
    for (u32 round = 0; round < 3; ++round) {
        Cost b, c, f, s, m, w;
        for (usize i = 0; i < at.size(); ++i) {
            const At& p = at[i];
            if (i % 16 == 0) {
                b.of([&] {
                    climate.reset();
                    columns->begin(climate, world.generation(), p.x, p.z, 4, world.level_min_y(), world.level_sections());
                });
                c.of([&] { area->begin(world, sampler, p.x, p.z, 4); });
                m.of([&] { carvers.begin(world, uncached, p.x, p.z, 4); });
            }
            terrain->begin(world, p.x, p.z);
            b.of([&] { columns->grid(climate, p.x, p.z, *grid, own.data()); });
            alignas(NoiseChunk) unsigned char room[sizeof(NoiseChunk)];
            NoiseChunk* chunk = nullptr;
            m.of([&] {
                mask->begin(world);
                carvers.mark(p.x, p.z, *mask);
            });
            // (The noise alone, then all of the ground with nothing carved, then as it is: each from the start, but that the
            // first finds the corners of the cells for all three.)
            c.of([&] { chunk = new (room) NoiseChunk(world, sampler, p.x, p.z, nullptr, area.get()); });
            f.of([&] { fill_from_noise(*chunk, *terrain); });
            for (const bool carved : {false, true}) {
                chunk->~NoiseChunk();
                chunk = new (room) NoiseChunk(world, sampler, p.x, p.z, nullptr, area.get());
                terrain->begin(world, p.x, p.z);
                (carved ? w : s).of([&] { build_terrain(world, *chunk, *grid, carved ? mask.get() : nullptr, *terrain); });
            }
            chunk->~NoiseChunk();
            g_sink = terrain->blocks[12345];
        }
        biomes.least(b), context.least(c), fill.least(f), solid.least(s), mark.least(m), whole.least(w);
    }
    const double n = static_cast<double>(at.size());
    biomes.print("gen stages: biomes", n, "chunk");
    context.print("gen stages: aquifer's surface", n, "chunk");
    fill.print("gen stages: density and aquifers", n, "chunk");
    solid.print("gen stages: ...and surface, ore veins", n, "chunk");
    whole.print("gen stages: ...and what is carved", n, "chunk");
    mark.print("gen stages: carvers, their marks", n, "chunk");
}

// The squares of starts around whatever is asked for, made as they are first needed.
struct Squares {
    explicit Squares(ChunkGenerator& g) : gen(g) {}
    ~Squares() {
        for (const GenStarts* s : made) delete s;
    }
    GenAround around(i32 x0, i32 z0, i32 side) {
        GenAround out;
        if (!gen.has_starts()) return out;
        out.sx0 = (x0 - kStartsReach) >> kStartsShift;
        out.sz0 = (z0 - kStartsReach) >> kStartsShift;
        for (i32 sz = out.sz0; sz <= (z0 + side - 1 + kStartsReach) >> kStartsShift; ++sz)
            for (i32 sx = out.sx0; sx <= (x0 + side - 1 + kStartsReach) >> kStartsShift; ++sx) {
                const GenStarts* found = nullptr;
                for (const GenStarts* s : made)
                    if (s->sx == sx && s->sz == sz) found = s;
                if (!found) made.push_back(found = gen.make_starts(sx, sz));
                out.squares[(sx - out.sx0) + (sz - out.sz0) * 3] = found;
            }
        return out;
    }
    ChunkGenerator& gen;
    std::vector<const GenStarts*> made;
};

// Terrain with what stands in it, as the pipeline has it made: an area at a time - and a chunk by itself.
void terrain_of_presets() {
    static constexpr const char* kNames[] = {"gen terrain: overworld", "gen terrain: nether", "gen terrain: end"};
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        if (!selected(kNames[preset])) continue;
        NoiseGenerator gen(kSeed, ported_structures(), preset);
        Squares squares(gen);
        const std::vector<At> at = places(10);
        for (const At& p : at) squares.around(p.x, p.z, 1);
        Cost all;
        for (u32 round = 0; round < 3; ++round) {
            Cost c;
            for (const At& p : at) {
                GenChunk made;
                const GenAround around = squares.around(p.x, p.z, 1);
                c.of([&] { gen.make_base(p.x, p.z, around, made); });
                g_sink = made.biome[0];
            }
            all.least(c);
        }
        Cost areas;
        for (u32 round = 0; round < 3; ++round) {
            Cost c;
            for (usize i = 0; i < at.size(); i += 16) {
                GenChunk made[16];
                GenChunk* area[16];
                for (u32 k = 0; k < 16; ++k) area[k] = &made[k];
                const GenAround around = squares.around(at[i].x, at[i].z, 4);
                c.of([&] { gen.make_bases(at[i].x, at[i].z, around, area); });
                g_sink = made[5].biome[0];
            }
            areas.least(c);
        }
        areas.print(kNames[preset], static_cast<double>(at.size()), "chunk");
        all.print((std::string(kNames[preset]) + ", chunk by chunk").c_str(), static_cast<double>(at.size()), "chunk");
    }
}

void starts_of_squares() {
    if (!selected("gen starts")) return;
    NoiseGenerator gen(kSeed, ported_structures());
    constexpr u32 kSquares = 12;
    Cost all;
    for (u32 round = 0; round < 3; ++round) {
        Cost c;
        for (u32 i = 0; i < kSquares; ++i) {
            GenStarts* s = nullptr;
            c.of([&] { s = gen.make_starts(static_cast<i32>(i * 7) - 40, static_cast<i32>(i * 5) - 30); });
            g_sink = s->bytes.size();
            delete s;
        }
        all.least(c);
    }
    all.print("gen starts", kSquares, "square of 256 chunks");
}

// What is made of terrain: the four passes of decoration over a square of chunks - in the pipeline's areas -, a chunk of
// each finished one, its light and its packet.
void after_terrain() {
    if (!selected("gen stages")) return;
    NoiseGenerator gen(kSeed, ported_structures());
    constexpr i32 kSide = 24;
    Cost decorate[GenPipeline::kPasses];
    u32 decorated = 0;
    static constexpr At kWhere[] = {{0, 0}, {-2000, 700}, {900, 1300}};
    Cost finish, light, packet, deflate;
    u32 finished = 0, lit = 0, packets = 0;
    for (const At& corner : kWhere) {
        Squares squares(gen);
        const i32 x0 = (corner.x >> 2) * 4, z0 = (corner.z >> 2) * 4;
        std::vector<std::unique_ptr<GenChunk>> chunks(kSide * kSide);
        for (auto& chunk : chunks) chunk = std::make_unique<GenChunk>();
        for (i32 i = 0; i < kSide * kSide / 16; ++i) {
            const i32 dx = i % (kSide / 4) * 4, dz = i / (kSide / 4) * 4;
            GenChunk* area[16];
            for (i32 k = 0; k < 16; ++k) area[k] = chunks[static_cast<usize>(dx + (k & 3) + (dz + (k >> 2)) * kSide)].get();
            gen.make_bases(x0 + dx, z0 + dz, squares.around(x0 + dx, z0 + dz, 4), area);
        }
        const auto at = [&](i32 x, i32 z) -> GenChunk* {
            const i32 dx = x - x0, dz = z - z0;
            return dx < 0 || dz < 0 || dx >= kSide || dz >= kSide ? nullptr : chunks[static_cast<usize>(dx + dz * kSide)].get();
        };
        for (u32 pass = 1; pass <= GenPipeline::kPasses; ++pass)
            for (i32 b = GenPipeline::area_b(pass, z0) - 1; b <= GenPipeline::area_b(pass, z0 + kSide) + 1; ++b)
                for (i32 a = GenPipeline::area_a(pass, x0) - 1; a <= GenPipeline::area_a(pass, x0 + kSide) + 1; ++a) {
                    GenChunk* area[16];
                    bool whole = true;
                    const i32 ax = GenPipeline::area_x0(pass, a), az = GenPipeline::area_z0(pass, b);
                    for (i32 i = 0; i < 16; ++i) {
                        area[i] = at(ax + (i & 3), az + (i >> 2));
                        whole = whole && area[i] && area[i]->version == pass - 1;
                    }
                    if (!whole) continue;
                    const GenAround around = squares.around(ax, az, 4);
                    decorate[pass - 1].of([&] { gen.decorate(area, ax, az, pass, around); });
                    decorated += 4;
                }
        // The finished ones, into a world of their own: the square's middle, all of whose chunks have been through every pass.
        base::Workers none(0);
        EmptyGenerator empty(63, 0);
        Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", empty, 256);
        ChunkMap map;
        const Layout layout = dim.layout();
        LightEngine engine(map, layout);
        SectionAllocator alloc;
        std::vector<std::unique_ptr<Chunk>> made;
        const i32 first = 6, last = kSide - 7;
        for (i32 dz = first; dz <= last; ++dz)
            for (i32 dx = first; dx <= last; ++dx) {
                GenChunk* g = at(x0 + dx, z0 + dz);
                if (!g || g->version != GenPipeline::kPasses) continue;
                LoadedChunk lc;
                std::string err;
                load_chunk({}, g->x, g->z, layout, gen, lc, err);
                finish.of([&] { made_chunk(*g, layout, lc); });
                ++finished;
                // (As Dimension::adopt has it.)
                auto c = std::make_unique<Chunk>(lc.chunk);
                for (u32 si = 0; si < layout.sections; ++si) {
                    c->sections[si] = Section{};
                    c->sections[si].copy_from(alloc, lc.chunk.sections[si]);
                }
                for (u32 li = 0; li < kMaxLightSections; ++li) c->sky[li].v = c->block[li].v = 0;
                c->biomes = nullptr;
                c->status = ChunkStatus::Generated;
                map.insert(c.get());
                light.of([&] {
                    for (u32 li = 0; li < layout.sections + 2; ++li) {
                        engine.queue_layer(*c, LightEngine::kSky, li, lc.chunk.sky[li]);
                        engine.queue_layer(*c, LightEngine::kBlock, li, lc.chunk.block[li]);
                    }
                    engine.init_chunk(*c);
                });
                made.push_back(std::move(c));
            }
        for (const auto& c : made) {
            bool around = true;
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx) around = around && map.find(c->x + dx, c->z + dz);
            if (!around) continue;
            light.of([&] { engine.light_chunk(*c); });
            ++lit;
        }
        base::ByteBuf body, frame;
        for (const auto& c : made) {
            if (c->status != ChunkStatus::Lit) continue;
            body.clear();
            frame.clear();
            packet.of([&] {
                for (u32 si = 0; si < layout.sections; ++si) c->sections[si].compact(alloc);
                engine.fold_layers(*c);
                write_chunk_body(body, *c, proto::kMaxBody);
            });
            deflate.of([&] { proto::frame_raw(frame, 256, {body.data, body.len}); });
            ++packets;
            g_sink = frame.len;
        }
        for (const auto& c : made) {
            engine.release_chunk(*c);
            for (u32 si = 0; si < layout.sections; ++si) c->sections[si].release(alloc);
            map.remove(c->x, c->z);
        }
    }
    Cost all;
    for (const Cost& c : decorate) all.seconds += c.seconds, all.cycles += c.cycles, all.instructions += c.instructions;
    all.print("gen stages: decoration", decorated, "chunk");
    finish.print("gen stages: finished chunk, its own light", finished, "chunk");
    // (Those at the edge are only taken in: what that costs is in the number, a little more than a chunk's own.)
    light.print("gen stages: light, on the tick thread", lit, "chunk");
    packet.print("gen stages: packet's body", packets, "chunk");
    deflate.print("gen stages: packet deflated", packets, "chunk");
}

double process_seconds() { return cpu_seconds(CLOCK_PROCESS_CPUTIME_ID); }

usize resident_bytes() {
#if defined(__linux__)
    long pages = 0, resident = 0;
    if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<usize>(resident) * static_cast<usize>(sysconf(_SC_PAGESIZE));
#else
    return 0;
#endif
}

// What the server does for its players' chunks (server/chunks.cpp: apply_view, pump_chunks, send_chunks) and nothing else,
// in a loop of ticks: a tick's work, then the workers' answers as they come.
struct Views {
    struct Player {
        i32 cx = 0, cz = 0;
        bool here = false;
        std::vector<At> wait;  // in its view and not sent
    };
    Views(ChunkGenerator& gen, u32 threads, i32 distance, u32 players)
        : pool(threads, 1),
          workers(pool, 0),
          dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, 256, &workers),
          view(distance),
          who(players) {}

    void move(u32 pi, i32 cx, i32 cz) {
        Player& p = who[pi];
        GenPipeline* const pipeline = dim.store().generation();
        if (pipeline) pipeline->hold(true);
        const i32 reach = view + 1 + (server::kLoadMargin - server::kViewMargin);
        std::vector<At> wait;
        for (i32 x = cx - view - 1; x <= cx + view + 1; ++x)
            for (i32 z = cz - view - 1; z <= cz + view + 1; ++z)
                if (server::in_view(cx, cz, view, x, z) && !(p.here && server::in_view(p.cx, p.cz, view, x, z)))
                    wait.push_back({x, z});
        for (const At& at : p.wait)
            if (server::in_view(cx, cz, view, at.x, at.z)) wait.push_back(at);
        p.wait.swap(wait);
        const bool had = p.here;
        const i32 ox = p.cx, oz = p.cz;
        p.cx = cx, p.cz = cz, p.here = true;
        if (had) {
            for (i32 z = oz - reach; z <= oz + reach; ++z)
                for (i32 x = ox - reach; x <= ox + reach; ++x)
                    if (dim.loading(x, z) && server::in_view(ox, oz, view, x, z, server::kLoadMargin) && !wanted(x, z))
                        dim.forget(x, z);
            for (i32 z = cz - reach; z <= cz + reach; ++z)
                for (i32 x = cx - reach; x <= cx + reach; ++x)
                    if (dim.loading(x, z) && server::in_view(cx, cz, view, x, z, server::kLoadMargin)) dim.give_up_turn(x, z);
        }
        dim.request(cx, cz);
        for (i32 ring = 1; ring <= reach; ++ring)
            for (i32 d = -ring; d <= ring; ++d) {
                const At at[4] = {{cx + d, cz - ring}, {cx + d, cz + ring}, {cx - ring, cz + d}, {cx + ring, cz + d}};
                for (const At& a : at)
                    if (server::in_view(cx, cz, view, a.x, a.z, server::kLoadMargin)) dim.request(a.x, a.z);
            }
        if (pipeline) pipeline->hold(false);
        // (What nobody's widened view holds leaves the world: Game::tend_chunks, ten seconds later there.)
        if (had) {
            for (i32 z = oz - reach; z <= oz + reach; ++z)
                for (i32 x = ox - reach; x <= ox + reach; ++x)
                    if (Chunk* c = dim.find(x, z); c && !wanted(x, z)) dim.unload(*c);
            dim.stopped().clear();
        }
    }
    bool wanted(i32 x, i32 z) const {
        for (const Player& p : who)
            if (p.here && server::in_view(p.cx, p.cz, view, x, z, server::kLoadMargin)) return true;
        return false;
    }
    // One tick: true once nobody waits for a chunk.
    bool tick() {
        const u64 t0 = base::now_ns();
        const double c0 = cpu_seconds(CLOCK_THREAD_CPUTIME_ID);
        dim.pump(++now, t0 + 10 * base::kNsPerMs);
        dim.ready().clear();
        dim.to_spawn().clear();
        bool done = true;
        for (Player& p : who) {
            const auto nearer = [&](const At& a, const At& b) {
                const i32 ax = a.x - p.cx, az = a.z - p.cz, bx = b.x - p.cx, bz = b.z - p.cz;
                return ax * ax + az * az < bx * bx + bz * bz;
            };
            const usize look = std::min<usize>(p.wait.size(), 128);
            std::partial_sort(p.wait.begin(), p.wait.begin() + static_cast<std::ptrdiff_t>(look), p.wait.end(), nearer);
            usize kept = 0, took = 0;
            for (usize i = 0; i < p.wait.size(); ++i) {
                Chunk* c = i < look ? dim.find(p.wait[i].x, p.wait[i].z) : nullptr;
                if (c && c->ticking && took < 64) {
                    if (const auto frame = dim.frame_if_ready(*c); !frame.empty()) {
                        bytes += frame.size();
                        ++sent;
                        ++took;
                        continue;
                    }
                }
                p.wait[kept++] = p.wait[i];
            }
            p.wait.resize(kept);
            done = done && kept == 0;
        }
        workers.kick();
        const double took = cpu_seconds(CLOCK_THREAD_CPUTIME_ID) - c0;
        worst = std::max(worst, took);
        tick_cpu += took;
        return done;
    }
    void idle(u64 until) {
        while (workers.in_flight() != 0 && workers.wait(until)) workers.poll(until);
        if (const u64 at = base::now_ns(); at < until) std::this_thread::sleep_for(std::chrono::nanoseconds(until - at));
    }

    base::WorkerPool pool;
    base::Workers workers;
    Dimension dim;
    i32 view;
    std::vector<Player> who;
    u64 now = 0, sent = 0, bytes = 0;
    double worst = 0, tick_cpu = 0;
};

std::vector<u32> thread_counts() {
    if (const char* only = std::getenv("GEN_THREADS")) return {static_cast<u32>(std::atoi(only))};
    const u32 hw = base::usable_processors();
    std::vector<u32> out = {1, 2, 3};
    if (hw > 3) out.push_back(hw);  // (as many as a server takes)
    return out;
}

void view_of_a_new_world() {
    for (const i32 distance : {12, 10}) {
        for (const u32 threads : thread_counts()) {
            const std::string name = "gen view " + std::to_string(distance) + ", " + std::to_string(threads) + " workers";
            if (!selected(name.c_str())) continue;
            const usize before = resident_bytes();
            NoiseGenerator gen(kSeed, ported_structures());
            Views views(gen, threads, distance, 1);
            const double cpu0 = process_seconds();
            const auto t0 = Clock::now();
            views.move(0, 0, 0);
            u64 next = base::now_ns();
            double first = 0;
            for (;;) {
                next += 50 * base::kNsPerMs;
                const bool done = views.tick();
                if (first == 0 && views.sent) first = std::chrono::duration<double>(Clock::now() - t0).count();
                if (done) break;
                views.idle(next);
            }
            const double wall = std::chrono::duration<double>(Clock::now() - t0).count(), cpu = process_seconds() - cpu0;
            const GenPipeline& p = *views.dim.store().generation();
            std::printf(
                "%-28s %6.2f s, first chunk %5.2f s, %6.1f chunks/s, %6.2f ms of CPU a chunk, %4.2f cores; tick: worst %5.2f ms, "
                "mean %4.2f ms; %llu sent, %llu terrains, %llu areas, %llu squares; %zu MiB, %zu kept\n",
                name.c_str(), wall, first, static_cast<double>(views.sent) / wall, cpu * 1e3 / static_cast<double>(views.sent),
                cpu / wall, views.worst * 1e3, views.tick_cpu * 1e3 / static_cast<double>(views.now),
                static_cast<unsigned long long>(views.sent), static_cast<unsigned long long>(p.terrains_made()),
                static_cast<unsigned long long>(p.areas_made()), static_cast<unsigned long long>(p.squares_made()),
                (resident_bytes() - before) >> 20, p.kept_bytes() >> 20);
            views.dim.store().stop_generation();
        }
    }
}

// Eight players, each flying a way of its own at a view of 10, a chunk further whenever what it sees has come: how many
// chunks a second that is, and what each of them cost - the borders of its way, which nobody is sent, with it.
void flight() {
    for (const u32 threads : thread_counts()) {
        const std::string name = "gen flight, " + std::to_string(threads) + " workers";
        if (!selected(name.c_str())) continue;
        constexpr u32 kPlayers = 8;
        constexpr i32 kDistance = 10, kSteps = 12;
        NoiseGenerator gen(kSeed, ported_structures());
        Views views(gen, threads, kDistance, kPlayers);
        const auto place = [](u32 pi, i32 step) -> At {
            static constexpr i32 kWay[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
            return {static_cast<i32>(pi % 4) * 200 + kWay[pi][0] * step, static_cast<i32>(pi / 4) * 200 + kWay[pi][1] * step};
        };
        // (Where they begin is there already.)
        for (u32 pi = 0; pi < kPlayers; ++pi) views.move(pi, place(pi, 0).x, place(pi, 0).z);
        while (!views.tick()) views.idle(base::now_ns() + 5 * base::kNsPerMs);
        const u64 sent0 = views.sent, now0 = views.now;
        const GenPipeline& p = *views.dim.store().generation();
        const u64 terrains0 = p.terrains_made(), areas0 = p.areas_made();
        const double cpu0 = process_seconds();
        views.worst = views.tick_cpu = 0;
        const auto t0 = Clock::now();
        std::vector<i32> step(kPlayers, 0);
        for (;;) {
            bool all = true;
            for (u32 pi = 0; pi < kPlayers; ++pi) {
                if (views.who[pi].wait.empty() && step[pi] < kSteps) {
                    ++step[pi];
                    views.move(pi, place(pi, step[pi]).x, place(pi, step[pi]).z);
                }
                all = all && step[pi] == kSteps && views.who[pi].wait.empty();
            }
            if (all) break;
            views.tick();
            views.idle(base::now_ns() + 5 * base::kNsPerMs);
        }
        const double wall = std::chrono::duration<double>(Clock::now() - t0).count(), cpu = process_seconds() - cpu0;
        const double sent = static_cast<double>(views.sent - sent0);
        std::printf(
            "%-28s %6.2f s, %6.1f chunks/s, %6.2f ms of CPU a chunk, %4.2f cores; %.0f sent, %llu terrains, %llu areas; a loop: "
            "worst %5.2f ms, mean %4.2f ms\n",
            name.c_str(), wall, sent / wall, cpu * 1e3 / sent, cpu / wall, sent,
            static_cast<unsigned long long>(p.terrains_made() - terrains0),
            static_cast<unsigned long long>(p.areas_made() - areas0), views.worst * 1e3,
            views.tick_cpu * 1e3 / static_cast<double>(views.now - now0));
        views.dim.store().stop_generation();
    }
}

// ---- the same world ------------------------------------------------------------------------------
// bench "gen hash": of chunks of every preset, as the pipeline finishes them, and of terrain by itself, a number made of all
// that is in them. Two builds that print the same made the same - over many more chunks than the goldens hold.

struct Hash {
    u64 h = 0x9E3779B97F4A7C15ull;
    void add(u64 v) {
        h = (h ^ v) * 0xD6E8FEB86659FD93ull;
        h ^= h >> 32;
    }
    void add(const void* bytes, usize n) {
        const u8* p = static_cast<const u8*>(bytes);
        for (; n >= 8; p += 8, n -= 8) add(load_le<u64>(p));
        u64 rest = 0;
        for (usize i = 0; i < n; ++i) rest |= u64{p[i]} << (8 * i);
        add(rest ^ n << 56);
    }
};

u64 hash_of(const GenChunk& g) {
    Hash h;
    h.add(static_cast<u64>(static_cast<u32>(g.x)) << 32 | static_cast<u32>(g.z));
    h.add(g.version);
    BlockState states[4096];
    for (u32 si = 0; si < g.sections_count; ++si) {
        g.sections[si].unpack(states);
        h.add(states, sizeof states);
    }
    for (u32 i = 0; i < g.sections_count * 4096u; ++i) h.add(g.biome_at(i));
    h.add(g.height, sizeof g.height);
    h.add(g.marks.data(), g.marks.size() * 4);
    for (const std::vector<SavedTick>* ticks : {&g.block_ticks, &g.fluid_ticks})
        for (const SavedTick& t : *ticks) h.add(u64{t.type} << 32 | u64{t.y} << 16 | u64{t.z} << 8 | t.x);
    for (const GenBlockEntity& e : g.block_entities) h.add(e.at), h.add(g.tags.data() + e.tag, e.len);
    h.add(g.entities.data(), g.entities.size());
    for (const GenNote& n : g.notes)
        h.add(static_cast<u32>(n.start_x)), h.add(static_cast<u32>(n.start_z)), h.add(n.structure), h.add(n.piece), h.add(n.seq),
            h.add(static_cast<u32>(n.words[0])), h.add(static_cast<u32>(n.words[1]));
    h.add(g.structure_boxes.data(), g.structure_boxes.size() * sizeof(StructureBox));
    return h.h;
}

void hashes() {
    static constexpr const char* kNames[] = {"gen hash: overworld", "gen hash: nether", "gen hash: end"};
    if (*g_filter == 0) return;
    const char* const wide = std::getenv("GEN_WIDE");
    const i32 side = wide ? std::atoi(wide) : 12;
    for (u32 preset = 0; preset < settings::preset::kCount; ++preset) {
        if (!selected(kNames[preset])) continue;
        for (const i64 seed : {kSeed, i64{-7319042}}) {
            NoiseGenerator gen(seed, ported_structures(), preset);
            struct Got {
                std::vector<std::pair<u64, u64>> chunks;
            } got;
            base::Workers workers(std::getenv("GEN_THREADS") ? static_cast<u32>(std::atoi(std::getenv("GEN_THREADS"))) : 3);
            GenPipeline pipeline(
                workers, gen,
                [](void* ctx, i32 cx, i32 cz, GenChunk* g) {
                    static_cast<Got*>(ctx)->chunks.emplace_back(
                        static_cast<u64>(static_cast<u32>(cx)) << 32 | static_cast<u32>(cz), hash_of(*g));
                    delete g;
                },
                &got);
            for (const At& at : places(10)) {
                if (((at.x | at.z) & 3) != 0) continue;  // (one a square)
                got.chunks.clear();
                u64 seq = 0;
                for (i32 z = 0; z < side; ++z)
                    for (i32 x = 0; x < side; ++x) pipeline.request(at.x + x, at.z + z, seq++);
                while (pipeline.waiting() != 0) {
                    workers.kick();
                    if (workers.poll() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                std::sort(got.chunks.begin(), got.chunks.end());
                Hash all;
                for (const auto& [where, h] : got.chunks) all.add(h);
                std::printf("%s, seed %lld, %d x %d chunks from %d, %d: %016llx\n", kNames[preset], static_cast<long long>(seed),
                            side, side, at.x, at.z, static_cast<unsigned long long>(all.h));
                std::fflush(stdout);
            }
            pipeline.stop();
            workers.drain();
            // Terrain by itself, a chunk here and a chunk there.
            Hash all;
            std::vector<GenAround> none(1);
            for (i32 i = 0; i < side * 8; ++i) {
                GenChunk g;
                gen.make_base(i * 37 - 1500, i * i * 13 - 2000, none[0], g);
                all.add(hash_of(g));
            }
            std::printf("%s, seed %lld, %d chunks of terrain: %016llx\n", kNames[preset], static_cast<long long>(seed), side * 8,
                        static_cast<unsigned long long>(all.h));
        }
    }
}

}  // namespace

void gen_benchmarks() {
    if (std::strstr(g_filter, "gen hash")) return hashes();
    terrain_steps();
    terrain_of_presets();
    starts_of_squares();
    after_terrain();
    view_of_a_new_world();
    flight();
}

}  // namespace benchmark
