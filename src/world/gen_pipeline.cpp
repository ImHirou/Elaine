// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/gen_pipeline.hpp"

#include <algorithm>
#include <bit>

namespace world {

namespace {

constexpr u64 kSweepEvery = 20;  // ticks between two looks at what is kept
// What a task is to the workers' scales, beside a chunk read from disk (2): the terrain of a
// chunk is the long one. (Chosen without a measurement.)
constexpr u32 kTerrainWeight = 8, kAreaWeight = 4, kStartsWeight = 4;

u64 chunk_key(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }

// The earliest request's first; of one request's, in the order they were found.
bool later(const auto& a, const auto& b) { return a.seq != b.seq ? a.seq > b.seq : a.order > b.order; }

#ifndef NDEBUG
// Whether two chunks that should be the same chunk are.
bool same(const GenChunk& a, const GenChunk& b) {
    if (a.x != b.x || a.z != b.z || a.version != b.version || a.decorated != b.decorated || a.sections_count != b.sections_count)
        return false;
    for (u32 si = 0; si < a.sections_count; ++si)
        for (u32 i = 0; i < 4096; ++i)
            if (a.sections[si].get(i) != b.sections[si].get(i)) return false;
    if (!std::equal(std::begin(a.cells), std::begin(a.cells) + a.sections_count * 64, std::begin(b.cells))) return false;
    for (u32 map = 0; map < heightmap::kCount; ++map)
        if (!std::equal(std::begin(a.height[map]), std::end(a.height[map]), std::begin(b.height[map]))) return false;
    return a.marks == b.marks && a.block_ticks.size() == b.block_ticks.size() && a.fluid_ticks.size() == b.fluid_ticks.size() &&
           a.block_entities.size() == b.block_entities.size() && a.tags == b.tags && a.notes == b.notes &&
           a.entities == b.entities && a.structure_boxes == b.structure_boxes;
}

u64 hash_of(const GenStarts& s) {
    u64 h = 0xcbf29ce484222325ull;
    for (const u8 b : s.bytes) h = (h ^ b) * 0x100000001b3ull;
    return h;
}
#endif

u64 square_key(i32 sx, i32 sz) { return chunk_key(sx, sz); }

}  // namespace

struct GenPipeline::AreaJob {
    GenChunk* area[16];
    i32 x0, z0;
    u32 pass;
    u32 node;
    GenAround around;
};

struct GenPipeline::TerrainJob {
    GenChunk* chunk;
    i32 x, z;
    GenAround around;
};

struct GenPipeline::StartsJob {
    GenStarts* starts;
    i32 sx, sz;
    u32 square;
};

GenPipeline::GenPipeline(base::Workers& workers, ChunkGenerator& gen, Made made, void* ctx)
    : workers_(workers), gen_(gen), made_(made), ctx_(ctx), has_starts_(gen.has_starts()) {
    // No more out than the workers will come to soon: what is handed to a worker cannot be
    // taken back when something more urgent turns up.
    cap_ = 2 * std::max<u32>(1, workers.threads());
}

GenPipeline::~GenPipeline() {
    DCHECK(running_ == 0);
    for (Node& n : nodes_)
        for (GenChunk* g : n.in) delete g;
    for (Square& s : squares_) delete s.starts;
}

// ---------------------------------------------------------------------------- nodes

u64 GenPipeline::key_of(u32 pass, i32 a, i32 b) {
    // (A chunk is within two million of the middle of the world, an area a quarter of that: 30 bits each.)
    return u64{pass} << 60 | (static_cast<u64>(static_cast<u32>(a)) & 0x3FFFFFFF) << 30 |
           (static_cast<u64>(static_cast<u32>(b)) & 0x3FFFFFFF);
}

GenPipeline::Node* GenPipeline::find(u32 pass, i32 a, i32 b) {
    const auto it = index_.find(key_of(pass, a, b));
    return it == index_.end() ? nullptr : &nodes_[it->second];
}

GenPipeline::Node& GenPipeline::node(u32 pass, i32 a, i32 b) {
    const u64 key = key_of(pass, a, b);
    const auto [it, added] = index_.try_emplace(key, 0);
    if (added) {
        if (free_.empty()) {
            it->second = static_cast<u32>(nodes_.size());
            nodes_.emplace_back();
        } else {
            it->second = free_.back();
            free_.pop_back();
        }
        Node& n = nodes_[it->second];
        n = Node{};
        n.index = it->second;
        n.key = key;
        n.a = a;
        n.b = b;
        n.pass = static_cast<u8>(pass);
        n.state = Node::kIdle;
        n.touched = now_;
    }
    return nodes_[it->second];
}

void GenPipeline::free_node(Node& n) {
    DCHECK(n.have == 0 && n.state != Node::kFree);
    if (n.counted) count(n, false);
    index_.erase(n.key);
    n.state = Node::kFree;
    n.wanted = false;
    free_.push_back(n.index);
}

void GenPipeline::drop(Node& n) {
    for (u32 slots = n.have; slots; slots &= slots - 1) {
        GenChunk*& g = n.in[std::countr_zero(slots)];
        kept_bytes_ -= bytes_of(*g);
        --kept_chunks_;
        delete g;
        g = nullptr;
    }
    n.have = 0;
    free_node(n);
}

// ---------------------------------------------------------------------------- what is wanted

void GenPipeline::want(Node& n, u64 seq) {
    if (n.wanted) return;  // (requests come in the order of their turns: the first to want it is the earliest)
    n.wanted = true;
    n.seq = seq;
    if (n.pass == kOutput) {
        if (n.state == Node::kRunning) return;
        return want(node(kPasses, n.a, n.b), seq);
    }
    if (has_starts_ && !n.counted) count(n, true);
    if (n.state == Node::kRunning) return;  // what is asked of it is on its way
    // What starts around it is asked for at once, whatever else it still waits for.
    const bool squares = ready(n);
    if (n.have == 0xFFFF || n.pass == 1) {
        if (squares) advance(n);
        return;
    }
    // The areas of the pass before that its chunks come from: two, half of it each.
    for (u32 slot = 0; slot < 16; ++slot) {
        if (n.have >> slot & 1) continue;
        const i32 x = area_x0(n.pass, n.a) + static_cast<i32>(slot & 3), z = area_z0(n.pass, n.b) + static_cast<i32>(slot >> 2);
        want(node(n.pass - 1u, area_a(n.pass - 1u, x), area_b(n.pass - 1u, z)), seq);
    }
}

// What a wanted node can start now that it has what it waited for: its area's task once all
// sixteen chunks and the squares around are here, the terrain of its chunks (pass 1) once the squares are.
void GenPipeline::advance(Node& n) {
    if (!n.wanted || n.state != Node::kIdle) return;
    if (n.have == 0xFFFF) {
        if (ready(n)) queue(n, kWhole);
        return;
    }
    if (n.pass != 1 || !ready(n)) return;
    for (u32 slot = 0; slot < 16; ++slot)
        if (!((n.have | n.making) >> slot & 1)) queue(n, slot);
}

// ---------------------------------------------------------------------------- what starts around

GenPipeline::Square* GenPipeline::find_square(i32 sx, i32 sz) {
    const auto it = square_index_.find(square_key(sx, sz));
    return it == square_index_.end() ? nullptr : &squares_[it->second];
}

GenPipeline::Square& GenPipeline::square(i32 sx, i32 sz) {
    const u64 key = square_key(sx, sz);
    const auto [it, added] = square_index_.try_emplace(key, 0);
    if (added) {
        if (free_squares_.empty()) {
            it->second = static_cast<u32>(squares_.size());
            squares_.emplace_back();
        } else {
            it->second = free_squares_.back();
            free_squares_.pop_back();
        }
        Square& s = squares_[it->second];
        s = Square{};
        s.index = it->second;
        s.key = key;
        s.sx = sx;
        s.sz = sz;
        s.state = Square::kAbsent;
        s.touched = now_;
    }
    return squares_[it->second];
}

namespace {

// The squares a structure can reach an area from: those of the chunks within kStartsReach of it.
struct Window {
    i32 sx0, sz0, sx1, sz1;
    Window(i32 x0, i32 z0)
        : sx0((x0 - kStartsReach) >> kStartsShift),
          sz0((z0 - kStartsReach) >> kStartsShift),
          sx1((x0 + 3 + kStartsReach) >> kStartsShift),
          sz1((z0 + 3 + kStartsReach) >> kStartsShift) {
        DCHECK(sx1 - sx0 <= 2 && sz1 - sz0 <= 2);
    }
};

}  // namespace

// A wanted node tells the squares around it, so that none of them goes while it waits.
void GenPipeline::count(Node& n, bool on) {
    DCHECK(n.counted != on);
    n.counted = on;
    const Window w(area_x0(n.pass, n.a), area_z0(n.pass, n.b));
    for (i32 sz = w.sz0; sz <= w.sz1; ++sz)
        for (i32 sx = w.sx0; sx <= w.sx1; ++sx) {
            Square& s = square(sx, sz);
            if (on) {
                ++s.wanters;
            } else {
                DCHECK(s.wanters != 0);
                --s.wanters;
            }
        }
}

// Whether every square around a node is here. One that is not is asked for, and the node is looked
// at again when it comes.
bool GenPipeline::ready(Node& n) {
    if (!has_starts_) return true;
    DCHECK(n.counted);
    bool all = true;
    const Window w(area_x0(n.pass, n.a), area_z0(n.pass, n.b));
    for (i32 sz = w.sz0; sz <= w.sz1; ++sz)
        for (i32 sx = w.sx0; sx <= w.sx1; ++sx) {
            Square& s = square(sx, sz);
            if (s.state == Square::kHere) continue;
            all = false;
            if (std::find(s.waiting.begin(), s.waiting.end(), n.index) == s.waiting.end()) s.waiting.push_back(n.index);
            if (s.state != Square::kAbsent) continue;
            s.state = Square::kQueued;
            s.seq = n.seq;
            heap_.push_back({s.seq, order_++, s.key, s.index, kSquare});
            std::push_heap(heap_.begin(), heap_.end(), [](const Entry& a, const Entry& b) { return later(a, b); });
        }
    return all;
}

void GenPipeline::around(const Node& n, GenAround& out) {
    out = GenAround{};
    if (!has_starts_) return;
    const Window w(area_x0(n.pass, n.a), area_z0(n.pass, n.b));
    out.sx0 = w.sx0;
    out.sz0 = w.sz0;
    for (i32 sz = w.sz0; sz <= w.sz1; ++sz)
        for (i32 sx = w.sx0; sx <= w.sx1; ++sx) {
            const Square* s = find_square(sx, sz);
            DCHECK(s && s->state == Square::kHere);
            out.squares[(sx - w.sx0) + (sz - w.sz0) * 3] = s->starts;
        }
}

// A task that is handed squares holds them until it is back.
void GenPipeline::pin(const GenAround& around, bool on) {
    for (const GenStarts* starts : around.squares) {
        if (!starts) continue;
        Square* s = find_square(starts->sx, starts->sz);
        DCHECK(s && s->starts == starts);
        if (on) {
            ++s->pins;
        } else {
            DCHECK(s->pins != 0);
            --s->pins;
        }
        s->touched = now_;
    }
}

void GenPipeline::drop_square(Square& s) {
    DCHECK(s.state == Square::kHere && s.pins == 0 && s.wanters == 0);
    kept_bytes_ -= bytes_of(*s.starts);
    --kept_squares_;
    delete s.starts;
    s.starts = nullptr;
    square_index_.erase(s.key);
    s.state = Square::kFree;
    s.waiting.clear();
    free_squares_.push_back(s.index);
}

void GenPipeline::queue(Node& n, u32 slot) {
    if (slot == kWhole) n.state = Node::kQueued;
    heap_.push_back({n.seq, order_++, n.key, n.index, slot});
    std::push_heap(heap_.begin(), heap_.end(), [](const Entry& a, const Entry& b) { return later(a, b); });
}

void GenPipeline::request(i32 cx, i32 cz, u64 seq) {
    DCHECK(!requests_.contains(chunk_key(cx, cz)));
    requests_[chunk_key(cx, cz)] = seq;
    Node& out = node(kOutput, area_a(kPasses, cx), area_b(kPasses, cz));
    const u32 bit = 1u << area_slot(kPasses, cx, cz);
    out.asked |= static_cast<u16>(bit);
    out.touched = now_;
    if (out.have & bit) return settle(out);  // made before, with its area
    // (Something was forgotten since what is wanted was last worked out: it is about to be, this chunk with the others.)
    if (!stale_) want(out, seq);
    start();
}

bool GenPipeline::forget(i32 cx, i32 cz) {
    if (!requests_.erase(chunk_key(cx, cz))) return false;
    if (Node* out = find(kOutput, area_a(kPasses, cx), area_b(kPasses, cz)))
        out->asked &= static_cast<u16>(~(1u << area_slot(kPasses, cx, cz)));
    // What was wanted for this chunk alone is wanted no more: found out when something is next started.
    stale_ = true;
    return true;
}

// What is wanted, from the requests that are left: the same as if they had just been made, in
// their order. (All of them, and all that is kept: whoever forgets much forgets it at once - hold().)
void GenPipeline::rebuild() {
    stale_ = false;
    ++rebuilt_;
    heap_.clear();
    for (Node& n : nodes_) {
        if (n.state == Node::kFree) continue;
        n.wanted = false;
        n.counted = false;
        if (n.state == Node::kQueued) n.state = Node::kIdle;
    }
    for (Square& s : squares_) {
        if (s.state == Square::kFree) continue;
        s.wanters = 0;
        s.waiting.clear();
        if (s.state == Square::kQueued) s.state = Square::kAbsent;
    }
    // (What is out with a worker goes on, and what waits for it is found again below: a node that
    // runs keeps its count of the squares it was handed as pins.)
    std::vector<std::pair<u64, u64>> turns;
    turns.reserve(requests_.size());
    for (const auto& [key, seq] : requests_) turns.push_back({seq, key});
    std::sort(turns.begin(), turns.end());
    for (const auto& [seq, key] : turns) {
        const i32 cx = static_cast<i32>(key >> 32), cz = static_cast<i32>(key);
        want(node(kOutput, area_a(kPasses, cx), area_b(kPasses, cz)), seq);
    }
}

// ---------------------------------------------------------------------------- chunks on their way

// A chunk at the version before `pass`, to the area of that pass that holds it.
GenPipeline::Node& GenPipeline::give(u32 pass, GenChunk* g) {
    Node& n = node(pass, area_a(pass, g->x), area_b(pass, g->z));
    const u32 slot = area_slot(pass, g->x, g->z);
    DCHECK(g->version == pass - 1);
    if (n.state == Node::kRunning || (n.have >> slot & 1)) {
        // Made a second time, for the sake of the area beside this one: the one that is here - or
        // was, and is with a worker - is the same chunk.
        DCHECK(n.state == Node::kRunning || same(*n.in[slot], *g));
        delete g;
        return n;
    }
    n.in[slot] = g;
    n.have |= static_cast<u16>(1u << slot);
    n.touched = now_;
    kept_bytes_ += bytes_of(*g);
    ++kept_chunks_;
    return n;
}

// After chunks came to it: an area that is wanted and has all sixteen can be run; of finished
// chunks, the ones that are asked for go.
void GenPipeline::settle(Node& n) {
    if (n.pass != kOutput) {
        if (n.have == 0xFFFF) advance(n);
        return;
    }
    for (u32 ready = n.asked & n.have; ready; ready &= ready - 1) {
        const u32 slot = static_cast<u32>(std::countr_zero(ready));
        GenChunk* g = n.in[slot];
        n.in[slot] = nullptr;
        n.have &= static_cast<u16>(~(1u << slot));
        n.asked &= static_cast<u16>(~(1u << slot));
        kept_bytes_ -= bytes_of(*g);
        --kept_chunks_;
        requests_.erase(chunk_key(g->x, g->z));
        made_(ctx_, g->x, g->z, g);
    }
    if (!n.asked) n.wanted = false;
    if (!n.asked && !n.have) free_node(n);
}

void GenPipeline::start() {
    if (held_ || stopped_) return;
    if (stale_) rebuild();
    while (running_ < cap_ && !heap_.empty()) {
        std::pop_heap(heap_.begin(), heap_.end(), [](const Entry& a, const Entry& b) { return later(a, b); });
        const Entry e = heap_.back();
        heap_.pop_back();
        if (e.slot == kSquare) {
            Square& s = squares_[e.node];
            if (s.state != Square::kQueued || s.key != e.key) continue;
            if (s.wanters == 0) {  // whoever wanted it does not any more
                s.state = Square::kAbsent;
                continue;
            }
            s.state = Square::kRunning;
            ++running_;
            workers_.submit({&starts_work, &starts_done, this, new StartsJob{nullptr, s.sx, s.sz, s.index}, 0, 0, 0, 0},
                            kStartsWeight);
            continue;
        }
        Node& n = nodes_[e.node];
        if (n.state == Node::kFree || n.key != e.key || !n.wanted) continue;
        if (e.slot == kWhole) {
            if (n.state != Node::kQueued) continue;
            auto* job = new AreaJob{{}, area_x0(n.pass, n.a), area_z0(n.pass, n.b), n.pass, n.index, {}};
            around(n, job->around);
            pin(job->around, true);
            for (u32 i = 0; i < 16; ++i) {
                job->area[i] = n.in[i];
                kept_bytes_ -= bytes_of(*n.in[i]);
                n.in[i] = nullptr;
            }
            kept_chunks_ -= 16;
            n.have = 0;
            n.state = Node::kRunning;
            ++running_;
            workers_.submit({&area_work, &area_done, this, job, 0, 0, 0, 0}, kAreaWeight);
        } else {
            if (n.state == Node::kRunning || ((n.have | n.making) >> e.slot & 1)) continue;
            n.making |= static_cast<u16>(1u << e.slot);
            const i32 x = area_x0(1, n.a) + static_cast<i32>(e.slot & 3), z = area_z0(1, n.b) + static_cast<i32>(e.slot >> 2);
            ++running_;
            auto* job = new TerrainJob{new GenChunk(), x, z, {}};
            around(n, job->around);
            pin(job->around, true);
            workers_.submit({&terrain_work, &terrain_done, this, job, 0, 0, 0, 0}, kTerrainWeight);
        }
    }
}

void GenPipeline::hold(bool on) {
    held_ = on;
    if (!on) start();
}

void GenPipeline::starts_work(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<StartsJob*>(t.data);
    job->starts = p.gen_.make_starts(job->sx, job->sz);
}

void GenPipeline::starts_done(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<StartsJob*>(t.data);
    --p.running_;
    ++p.squares_made_;
    Square& s = p.squares_[job->square];
    DCHECK(s.state == Square::kRunning && s.sx == job->sx && s.sz == job->sz && job->starts);
    s.starts = job->starts;
    s.starts->sx = s.sx;
    s.starts->sz = s.sz;
    s.state = Square::kHere;
    s.touched = p.now_;
    p.kept_bytes_ += bytes_of(*s.starts);
    ++p.kept_squares_;
#ifndef NDEBUG
    // Made a second time, it is the same square.
    const auto [seen, first] = p.square_hash_.try_emplace(s.key, hash_of(*s.starts));
    DCHECK(first || seen->second == hash_of(*s.starts));
#endif
    delete job;
    // Whoever waited for it: a node whose place has gone to another since is looked at for nothing.
    std::vector<u32> waiting;
    waiting.swap(s.waiting);
    for (const u32 index : waiting)
        if (p.nodes_[index].state != Node::kFree) p.advance(p.nodes_[index]);
    p.start();
}

void GenPipeline::terrain_work(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<TerrainJob*>(t.data);
    p.gen_.make_base(job->x, job->z, job->around, *job->chunk);
}

void GenPipeline::terrain_done(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<TerrainJob*>(t.data);
    GenChunk* g = job->chunk;
    p.pin(job->around, false);
    delete job;
    --p.running_;
    ++p.terrains_;
    Node& n = p.node(1, area_a(1, g->x), area_b(1, g->z));
    n.making &= static_cast<u16>(~(1u << area_slot(1, g->x, g->z)));
    p.settle(p.give(1, g));
    p.start();
}

void GenPipeline::area_work(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<AreaJob*>(t.data);
    p.gen_.decorate(job->area, job->x0, job->z0, job->pass, job->around);
}

void GenPipeline::area_done(base::Task& t) {
    auto& p = *static_cast<GenPipeline*>(t.ctx);
    auto* job = static_cast<AreaJob*>(t.data);
    --p.running_;
    ++p.areas_;
    p.pin(job->around, false);
    {
        Node& ran = p.nodes_[job->node];
        DCHECK(ran.state == Node::kRunning && ran.pass == job->pass);
        // It has nothing left: whoever needs what it made again has it made again.
        p.free_node(ran);
    }
    // Its sixteen go on: to the two areas of the next pass, or - finished - to who asked.
    Node* next[16];
    u32 count = 0;
    for (GenChunk* g : job->area) {
        Node* to = &p.give(job->pass + 1, g);
        if (std::find(next, next + count, to) == next + count) next[count++] = to;
    }
    for (u32 i = 0; i < count; ++i) p.settle(*next[i]);
    delete job;
    p.start();
}

// ---------------------------------------------------------------------------- what is kept

void GenPipeline::tick(u64 now) {
    now_ = now;
    if (stale_) start();
    if (now_ - swept_ >= kSweepEvery) sweep();
}

void GenPipeline::sweep() {
    swept_ = now_;
    constexpr u32 kIsSquare = 1u << 31;
    std::vector<std::pair<u64, u32>> kept;
    for (Node& n : nodes_) {
        // What a request waits for stays, and so does what a worker will come back to.
        if (n.state != Node::kIdle || n.wanted || n.making || n.asked) continue;
        if (!n.have) {
            free_node(n);
        } else if (now_ - n.touched >= keep_) {
            drop(n);
        } else if (kept_bytes_ > budget_) {
            kept.push_back({n.touched, n.index});
        }
    }
    for (Square& s : squares_) {
        // ...and what a task was handed, or a node that is wanted has around it.
        if (s.state == Square::kAbsent && s.wanters == 0 && s.waiting.empty()) {
            square_index_.erase(s.key);
            s.state = Square::kFree;
            free_squares_.push_back(s.index);
            continue;
        }
        if (s.state != Square::kHere || s.pins || s.wanters) continue;
        if (now_ - s.touched >= keep_) {
            drop_square(s);
        } else if (kept_bytes_ > budget_) {
            kept.push_back({s.touched, s.index | kIsSquare});
        }
    }
    if (kept_bytes_ <= budget_) return;
    std::sort(kept.begin(), kept.end());
    for (const auto& [touched, index] : kept) {
        if (kept_bytes_ <= budget_) break;
        if (index & kIsSquare) {
            drop_square(squares_[index & ~kIsSquare]);
        } else {
            drop(nodes_[index]);
        }
    }
}

}  // namespace world
