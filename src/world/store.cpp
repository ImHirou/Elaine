// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/store.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <tuple>
#include <utility>

#include "base/log.hpp"

namespace world {

namespace {

constexpr u64 kWriteDelay = 100;     // ticks a chunk's bytes wait for others of its region: 5 s
constexpr usize kWriteAtOnce = 256;  // ...unless this many are waiting
constexpr u64 kCloseAfter = 1200;    // ticks a region stays open with nobody using it: a minute
constexpr u64 kRetryAfter = 200;     // ticks until a write that failed is tried again

u64 key_of(i32 rx, i32 rz) { return (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz); }
u16 local_of(i32 cx, i32 cz) { return static_cast<u16>((static_cast<u32>(cz) & 31) << 5 | (static_cast<u32>(cx) & 31)); }

}  // namespace

struct ChunkStore::LoadJob {
    ChunkStore* store;
    i32 cx, cz;
    u64 seq;
    // It waits for its turn (queue_), or for the table of its region (Region::waiting); a worker has it;
    // or, with everything but its blocks in `out`, it waits for those (kUnmade), and a worker has it once
    // more to put them in (kMade). What a worker has, nobody else looks into.
    enum At : u8 { kQueued, kTable, kOut, kUnmade, kMade } at = kQueued;
    bool dropped = false;      // nobody wants it any more: the queue, or the region, throws it away when it comes to it
    Region* region = nullptr;  // whose file is read, null when none is
    base::File fd = base::kNoFile;
    RegionEntry entry = {};
    Blob* blob = nullptr;
    LoadedChunk* out = nullptr;
    std::string error = {};
    GenChunk* made = nullptr;  // the second time round: the blocks `out` was waiting for
};
struct ChunkStore::OpenJob {
    ChunkStore* store;
    Region* region;
    std::string path;
    bool create, writes;
    RegionFile* file = nullptr;
    bool ok = false;
    std::string error;
};
struct ChunkStore::WriteJob {
    ChunkStore* store;
    Region* region;
    RegionFile* file;  // the job's while it runs
    std::vector<Item> items;
    bool sync;
    bool ok = false;
    std::string error;
};

ChunkStore::ChunkStore(base::Workers& workers, const Layout& layout, ChunkGenerator& gen, std::string dir, bool sync, bool writes)
    : workers_(workers), layout_(layout), gen_(gen), dir_(std::move(dir)), sync_(sync), writes_(writes) {
    if (gen_.staged()) pipeline_ = std::make_unique<GenPipeline>(workers_, gen_, &made, this);
    if (dir_.empty()) return;
    std::error_code ec;
    if (writes_) std::filesystem::create_directories(dir_, ec);
    if (ec) {
        LOG_ERROR("cannot make %s: %s - the world will not be saved", dir_.c_str(), ec.message().c_str());
        failed_ = true;
    }
    // The regions that exist: asked of the directory once, so that a chunk of a region that has no
    // file is known to be the generator's without touching the disk.
    for (std::filesystem::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        int rx = 0, rz = 0, used = 0;
        if (std::sscanf(name.c_str(), "r.%d.%d.rgn%n", &rx, &rz, &used) == 2 && static_cast<usize>(used) == name.size())
            region(rx, rz).state = Region::kClosed;
    }
}

void ChunkStore::finish() {
    // (Waiting for the workers is not waiting for every chunk that is asked for to be read or made:
    // what is out comes back, and nothing new is begun meanwhile.)
    held_ = true;
    if (pipeline_) pipeline_->hold(true);
    if (!persistent() || !writes_) {
        workers_.drain();
    } else {
        flush_ = true;
        u64 before = written_;
        for (u32 idle = 0;;) {
            tick(now_);
            workers_.drain();
            if (waiting_ == 0 && jobs_ == 0) break;
            // A round may only open a region; three that write nothing mean that what is left waits
            // on a region that cannot be written.
            idle = written_ == before ? idle + 1 : 0;
            before = written_;
            if (idle >= 3) {
                LOG_ERROR("%zu chunk(s) could not be saved", waiting_);
                break;
            }
            now_ += kRetryAfter;  // (nobody is counting ticks any more)
        }
        flush_ = false;
    }
    held_ = false;
    if (pipeline_) pipeline_->hold(false);
    begin_loads();
}

ChunkStore::~ChunkStore() {
    // What is still out with a worker points into this object: have it back first.
    stop_generation();
    workers_.drain();
    for (LoadedChunk* lc : loaded_) delete lc;
    for (const Arrival& a : ring_) delete a.chunk;
    for (LoadJob* job : queue_)
        if (job->dropped) delete job;  // (the others are among those that are coming)
    for (auto& [key, job] : coming_) {
        delete job->out;
        delete job;
    }
    for (auto& [key, k] : kept_) std::free(k.blob);
    for (auto& [key, r] : regions_) {
        for (const Item& it : r->pending) std::free(it.blob);
        for (const Item& it : r->in_flight) std::free(it.blob);
        delete r->file;
        delete r;
    }
}

ChunkStore::Region& ChunkStore::region(i32 rx, i32 rz) {
    Region*& r = regions_[key_of(rx, rz)];
    if (!r) {
        r = new Region();
        r->rx = rx;
        r->rz = rz;
    }
    return *r;
}

ChunkStore::Region* ChunkStore::find_region(i32 rx, i32 rz) {
    const auto it = regions_.find(key_of(rx, rz));
    return it == regions_.end() ? nullptr : it->second;
}

std::string ChunkStore::path_of(const Region& r) const {
    return dir_ + "/r." + std::to_string(r.rx) + "." + std::to_string(r.rz) + ".rgn";
}

ChunkStore::Blob* ChunkStore::find(std::vector<Item>& items, u16 index) {
    for (Item& it : items)
        if (it.index == index) return it.blob;
    return nullptr;
}

void ChunkStore::release(Blob* b) {
    if (--b->refs == 0) std::free(b);
}

// ---------------------------------------------------------------------------- loading

// A request's chunk is done - or, with none, will never be: handed on if it is its turn, with
// whatever was waiting behind it.
void ChunkStore::arrive(u64 seq, LoadedChunk* chunk) {
    const u64 mask = ring_.size() - 1;
    ring_[seq & mask] = {chunk, true};
    while (handed_ != asked_ && ring_[handed_ & mask].here) {
        Arrival& a = ring_[handed_++ & mask];
        if (a.chunk) loaded_.push_back(a.chunk);
        a = {};
    }
}

void ChunkStore::load(i32 cx, i32 cz) {
    const u64 seq = asked_++;
    if (UNLIKELY(asked_ - handed_ > ring_.size())) {
        // (As many places as there are requests that have not been handed on.)
        std::vector<Arrival> wider(std::max<usize>(64, ring_.size() * 2));
        for (u64 at = handed_; at + 1 < asked_; ++at) wider[at & (wider.size() - 1)] = ring_[at & (ring_.size() - 1)];
        ring_.swap(wider);
    }
    auto* job = new LoadJob{this, cx, cz, seq};
    DCHECK(!coming_.contains(key_of(cx, cz)));
    coming_[key_of(cx, cz)] = job;
    // A chunk that the generator makes in stages and nothing is kept of is no work for a worker yet:
    // whose turn it is, is the pipeline's to say.
    if (pipeline_ && nothing_kept(cx, cz)) return await_made(job);
    queue_.push_back(job);
    begin_loads();
}

// Its turn never comes. (The queue is gone through when it holds more of these than of what is wanted: it is
// never longer than twice that, and each of them costs a look or two.)
void ChunkStore::drop_queued(LoadJob* job) {
    job->dropped = true;
    if (++dropped_ < 64 || dropped_ * 2 <= queue_.size()) return;
    std::erase_if(queue_, [](LoadJob* j) {
        if (!j->dropped) return false;
        delete j;
        return true;
    });
    dropped_ = 0;
}

void ChunkStore::begin_loads() {
    while (!queue_.empty()) {
        LoadJob* job = queue_.front();
        if (!job->dropped && (held_ || stopped_ || begun_ + loaded_.size() >= kLoadsAtOnce)) return;
        queue_.pop_front();
        if (UNLIKELY(job->dropped)) {
            --dropped_;
            delete job;
        } else {
            begin(job);
        }
    }
}

// Is it known that there are no bytes of the chunk? (Of a region that has no file nothing is known, and
// nothing is kept here for having been asked: a client may ask its way across the world.)
bool ChunkStore::nothing_kept(i32 cx, i32 cz) {
    if (UNLIKELY(!writes_) && kept_.contains(key_of(cx, cz))) return false;
    Region* r = persistent() ? find_region(cx >> 5, cz >> 5) : nullptr;
    if (!r) return true;
    const u16 index = local_of(cx, cz);
    if (find(r->pending, index) || find(r->in_flight, index)) return false;
    if (r->state == Region::kOpen) {
        r->last_used = now_;
        return r->index[index].sector == 0;
    }
    return r->state == Region::kNone || r->state == Region::kFailed;
}

// A load's turn has come: a worker is handed the newest bytes there are of the chunk - what waits to be
// written, then what is being written, then what is in the file.
void ChunkStore::begin(LoadJob* job) {
    ++begun_;
    if (UNLIKELY(!writes_)) {
        if (const auto it = kept_.find(key_of(job->cx, job->cz)); it != kept_.end()) {
            job->blob = it->second.blob;
            ++job->blob->refs;
            return hand_out(job);
        }
    }
    Region* r = persistent() ? find_region(job->cx >> 5, job->cz >> 5) : nullptr;
    if (!r) return hand_out(job);
    r->last_used = now_;
    const u16 index = local_of(job->cx, job->cz);
    Blob* blob = find(r->pending, index);
    if (!blob) blob = find(r->in_flight, index);
    if (blob) {
        ++blob->refs;
        job->blob = blob;
        return hand_out(job);
    }
    switch (r->state) {
        case Region::kNone:
        case Region::kFailed: return hand_out(job);
        case Region::kOpen: return read_known(*r, job);
        case Region::kClosed:
        case Region::kOpening:
            job->at = LoadJob::kTable;
            r->waiting.push_back(job);
            if (r->state == Region::kClosed) start_open(*r, false);
            return;
    }
}

// The table of its region is here, and says where in the file the chunk is, or that it is not there.
void ChunkStore::read_known(Region& r, LoadJob* job) {
    if (const RegionEntry& e = r.index[local_of(job->cx, job->cz)]; e.sector) {
        ++r.readers;
        job->region = &r;
        job->fd = r.file->fd;
        job->entry = e;
    }
    hand_out(job);
}

void ChunkStore::hand_out(LoadJob* job) {
    if (pipeline_ && !job->region && !job->blob) {  // nothing to read after all
        --begun_;
        return await_made(job);
    }
    job->at = LoadJob::kOut;
    ++jobs_;
    workers_.submit({&load_work, &load_done, this, job, 0, 0, 0, 0}, 2);
}

// The chunk has everything but its blocks - all that was read of it, or, of one of which nothing is
// kept, nothing: load_chunk then only says what the chunk is to be. The pipeline is asked for them, and
// made() goes on.
void ChunkStore::await_made(LoadJob* job) {
    if (!job->out) {
        job->out = new LoadedChunk();
        load_chunk({}, job->cx, job->cz, layout_, gen_, *job->out, job->error);
    }
    DCHECK(job->out->unmade);
    job->at = LoadJob::kUnmade;
    pipeline_->request(job->cx, job->cz, job->seq);
}

void ChunkStore::made(void* ctx, i32 cx, i32 cz, GenChunk* chunk) {
    ChunkStore& s = *static_cast<ChunkStore*>(ctx);
    const auto it = s.coming_.find(key_of(cx, cz));
    DCHECK(it != s.coming_.end() && it->second->at == LoadJob::kUnmade);
    LoadJob* job = it->second;
    job->made = chunk;
    job->at = LoadJob::kMade;
    ++s.begun_;
    ++s.jobs_;
    s.workers_.submit({&load_work, &load_done, &s, job, 0, 0, 0, 0}, 2);
}

bool ChunkStore::forget(i32 cx, i32 cz, bool unmade_only) {
    const auto it = coming_.find(key_of(cx, cz));
    if (it == coming_.end()) return false;
    LoadJob* job = it->second;
    // (One that is made is worth more than the step that is left of it: it comes.)
    if (job->at == LoadJob::kMade || (unmade_only && job->at != LoadJob::kUnmade)) return false;
    coming_.erase(it);
    arrive(job->seq, nullptr);
    switch (job->at) {
        case LoadJob::kQueued: drop_queued(job); break;
        case LoadJob::kTable: job->dropped = true; break;
        case LoadJob::kOut: break;  // (the worker's until it is back: load_done finds that nobody waits for it)
        case LoadJob::kUnmade:
            pipeline_->forget(cx, cz);
            delete job->out;
            delete job;
            break;
        case LoadJob::kMade: break;
    }
    return true;
}

void ChunkStore::load_work(base::Task& t) {
    auto* job = static_cast<LoadJob*>(t.data);
    ChunkStore& s = *job->store;
    if (job->made) {
        // The second time: the blocks have come. The sections change hands; palettes of biomes,
        // heightmaps and the rest are worked out here.
        made_chunk(*job->made, s.layout_, *job->out);
        delete job->made;
        job->made = nullptr;
        return;
    }
    thread_local std::vector<u8> raw;
    std::span<const u8> bytes;
    if (job->blob) {
        bytes = {job->blob->data(), job->blob->len};
    } else if (job->region) {
        if (region_read(job->fd, job->entry, raw, job->error)) bytes = raw;
    }
    auto* lc = new LoadedChunk();
    if (job->error.empty() && load_chunk(bytes, job->cx, job->cz, s.layout_, s.gen_, *lc, job->error)) {
        job->out = lc;
        return;
    }
    // What is on disk for it cannot be read. The world goes on with what the generator makes there;
    // the bytes stay where they are until the chunk is saved again.
    delete lc;
    lc = new LoadedChunk();
    std::string ignored;
    load_chunk({}, job->cx, job->cz, s.layout_, s.gen_, *lc, ignored);
    job->out = lc;
}

void ChunkStore::load_done(base::Task& t) {
    auto* job = static_cast<LoadJob*>(t.data);
    ChunkStore& s = *job->store;
    --s.jobs_;
    --s.begun_;
    if (job->region) --job->region->readers;
    if (job->blob) s.release(job->blob);
    job->region = nullptr;
    job->blob = nullptr;
    const auto it = s.coming_.find(key_of(job->cx, job->cz));
    if (UNLIKELY(it == s.coming_.end() || it->second != job)) {
        // Forgotten while the worker had it - and asked for again since, it may be: then another is on its way.
        delete job->out;
        delete job;
        return s.begin_loads();
    }
    if (!job->error.empty()) LOG_ERROR("chunk %d, %d cannot be read (%s): generated anew", job->cx, job->cz, job->error.c_str());
    job->error.clear();
    if (job->out->unmade) {
        // What was read of it has no blocks, and the generator makes its chunks in stages: it waits for them.
        s.await_made(job);
    } else {
        s.coming_.erase(it);
        s.arrive(job->seq, job->out);
        delete job;
    }
    s.begin_loads();
}

// ---------------------------------------------------------------------------- regions

void ChunkStore::start_open(Region& r, bool create) {
    r.state = Region::kOpening;
    r.want_create = create;
    auto* job = new OpenJob{this, &r, path_of(r), create, writes_, nullptr, false, {}};
    ++jobs_;
    workers_.submit({&open_work, &open_done, this, job, 0, 0, 0, 0}, 1);
}

void ChunkStore::open_work(base::Task& t) {
    auto* job = static_cast<OpenJob*>(t.data);
    job->file = new RegionFile();
    job->ok = job->file->open(job->path, job->create, job->error, job->writes);
}

void ChunkStore::open_done(base::Task& t) {
    auto* job = static_cast<OpenJob*>(t.data);
    ChunkStore& s = *job->store;
    Region& r = *job->region;
    --s.jobs_;
    if (job->ok) {
        r.state = Region::kOpen;
        r.file = job->file;
        r.index = std::make_unique_for_overwrite<RegionEntry[]>(kRegionChunks);
        std::memcpy(r.index.get(), r.file->table, sizeof r.file->table);
        r.last_used = s.now_;
    } else {
        delete job->file;
        if (job->error.empty()) {
            r.state = Region::kNone;  // the file is gone: its chunks are the generator's
        } else {
            // A region that cannot be read is not written either: whatever is in it stays as it is.
            r.state = Region::kFailed;
            s.failed_ = true;
            LOG_ERROR("%s - its chunks are generated anew and will not be saved", job->error.c_str());
        }
    }
    std::vector<LoadJob*> waiting;
    waiting.swap(r.waiting);
    for (LoadJob* load : waiting) {
        if (UNLIKELY(load->dropped)) {
            --s.begun_;
            delete load;
        } else if (r.state == Region::kOpen) {
            s.read_known(r, load);
        } else {
            s.hand_out(load);
        }
    }
    delete job;
    s.begin_loads();
}

std::vector<std::pair<i32, i32>> ChunkStore::nearest_in_files(i32 cx, i32 cz, usize most) const {
    constexpr i64 kFarthest = 1 << 21;  // (chunks: a file's name may say any number, and the world ends at thirty million blocks)
    // How far a region's nearest chunk may be, squared: the regions are looked into in that order, and no more of them than it
    // takes.
    const auto off = [](i64 at, i64 first) { return at < first ? first - at : std::max<i64>(0, at - first - 31); };
    std::vector<std::tuple<i64, i32, i32, const Region*>> regions;
    for (const auto& [key, r] : regions_) {
        if (r->state == Region::kNone || r->state == Region::kFailed) continue;
        const i64 x = i64{r->rx} * 32, z = i64{r->rz} * 32;
        if (std::max(std::abs(x), std::abs(z)) > kFarthest) continue;
        const i64 dx = off(cx, x), dz = off(cz, z);
        regions.emplace_back(dx * dx + dz * dz, r->rx, r->rz, r);
    }
    std::sort(regions.begin(), regions.end());
    std::vector<std::tuple<i64, i32, i32>> found;
    for (const auto& [nearest, rx, rz, r] : regions) {
        if (found.size() >= most) {
            std::sort(found.begin(), found.end());
            found.resize(most);
            if (most == 0 || std::get<0>(found.back()) <= nearest) break;
        }
        const auto file = std::make_unique<RegionFile>();
        std::string err;
        if (!file->open(path_of(*r), false, err, false)) continue;  // (whoever asks for a chunk of it is told: open_done)
        for (i32 i = 0; i < static_cast<i32>(kRegionChunks); ++i) {
            if (file->table[i].sector == 0) continue;
            const i32 x = rx * 32 + (i & 31), z = rz * 32 + (i >> 5);
            const i64 dx = i64{x} - cx, dz = i64{z} - cz;
            found.emplace_back(dx * dx + dz * dz, x, z);
        }
    }
    std::sort(found.begin(), found.end());
    found.resize(std::min(found.size(), most));
    std::vector<std::pair<i32, i32>> out;
    for (const auto& [d2, x, z] : found) out.emplace_back(x, z);
    return out;
}

// ---------------------------------------------------------------------------- saving

void ChunkStore::save(i32 cx, i32 cz, std::span<const u8> bytes) {
    DCHECK(persistent());
    auto* blob = static_cast<Blob*>(std::malloc(sizeof(Blob) + bytes.size()));
    if (UNLIKELY(!blob)) std::abort();
    blob->refs = 1;
    blob->len = static_cast<u32>(bytes.size());
    copy_bytes(blob->data(), bytes.data(), bytes.size());
    if (UNLIKELY(!writes_)) return keep(cx, cz, blob);
    Region& r = region(cx >> 5, cz >> 5);
    r.last_used = now_;
    const u16 index = local_of(cx, cz);
    for (Item& it : r.pending) {
        if (it.index != index) continue;
        release(it.blob);
        it.blob = blob;
        return;
    }
    if (r.pending.empty()) r.first_pending = now_;
    r.pending.push_back({index, blob});
    ++waiting_;
    if (!r.listed) {
        r.listed = true;
        dirty_.push_back(&r);
    }
}

// ...where nothing is written: they are what the chunk is read from (begin) for as long as the server runs - or until what was
// saved since is more than is kept.
void ChunkStore::keep(i32 cx, i32 cz, Blob* blob) {
    const u64 key = key_of(cx, cz);
    const auto [it, fresh] = kept_.try_emplace(key);
    Kept& k = it->second;
    if (fresh) {
        k.at = kept_order_.insert(kept_order_.end(), key);
    } else {
        kept_bytes_ -= k.blob->len + kKeptOverhead;
        release(k.blob);
        kept_order_.splice(kept_order_.end(), kept_order_, k.at);
    }
    k.blob = blob;
    kept_bytes_ += blob->len + kKeptOverhead;
    while (kept_bytes_ > most_kept_ && kept_.size() > 1) {
        const auto oldest = kept_.find(kept_order_.front());
        if (!forgot_)
            LOG_WARN("%s is not written, and more was changed in it than is kept: what is longest ago is as it was",
                     dir_.c_str());
        forgot_ = true;
        kept_bytes_ -= oldest->second.blob->len + kKeptOverhead;
        release(oldest->second.blob);
        kept_order_.pop_front();
        kept_.erase(oldest);
    }
}

bool ChunkStore::written(i32 cx, i32 cz) {
    if (!writes_) return true;
    Region* r = find_region(cx >> 5, cz >> 5);
    const u16 index = local_of(cx, cz);
    return !r || (!find(r->pending, index) && !find(r->in_flight, index));
}

void ChunkStore::hurry(i32 cx, i32 cz) {
    if (Region* r = find_region(cx >> 5, cz >> 5)) r->urgent = !r->pending.empty();
}

void ChunkStore::start_write(Region& r) {
    r.writing = true;
    r.urgent = false;
    auto* job = new WriteJob{this, &r, r.file, {}, sync_, false, {}};
    job->items.swap(r.pending);
    waiting_ -= job->items.size();
    // The loads that come while it is written are served from these bytes.
    for (const Item& it : job->items) {
        if (Blob* older = find(r.in_flight, it.index)) {
            std::erase_if(r.in_flight, [&](const Item& o) { return o.blob == older; });
            release(older);
        }
        ++it.blob->refs;
        r.in_flight.push_back(it);
    }
    ++jobs_;
    // (A long one: up to 256 chunks to deflate, and the disk to wait for twice. Nobody waits for it - what is asked for meanwhile
    // is read from `in_flight` -, and the worker that is kept for what is short is not to stand behind it.)
    workers_.submit_long({&write_work, &write_done, this, job, 0, 0, 0, 0}, static_cast<u32>(4 * job->items.size()));
}

void ChunkStore::write_work(base::Task& t) {
    auto* job = static_cast<WriteJob*>(t.data);
    std::vector<RegionFile::Put> batch;
    batch.reserve(job->items.size());
    for (const Item& it : job->items) batch.push_back({it.index, {it.blob->data(), it.blob->len}});
    job->ok = job->file->write(batch, job->sync, job->error);
}

void ChunkStore::write_done(base::Task& t) {
    auto* job = static_cast<WriteJob*>(t.data);
    ChunkStore& s = *job->store;
    Region& r = *job->region;
    --s.jobs_;
    r.writing = false;
    r.last_used = s.now_;
    if (job->ok) {
        std::memcpy(r.index.get(), r.file->table, sizeof r.file->table);
        s.written_ += job->items.size();
        for (const Item& it : job->items) {
            // Out of in_flight - unless a later write of the same chunk has taken its place there.
            std::erase_if(r.in_flight, [&](const Item& o) {
                if (o.blob != it.blob) return false;
                s.release(o.blob);
                return true;
            });
            s.release(it.blob);
        }
    } else {
        // Not written: the bytes wait again, behind whatever newer ones came in the meantime.
        LOG_ERROR("%s: %s - %zu chunk(s) wait to be written again", s.path_of(r).c_str(), job->error.c_str(), job->items.size());
        s.failed_ = true;
        r.retry_at = s.now_ + kRetryAfter;
        for (const Item& it : job->items) {
            std::erase_if(r.in_flight, [&](const Item& o) {
                if (o.blob != it.blob) return false;
                s.release(o.blob);
                return true;
            });
            if (find(r.pending, it.index)) {
                s.release(it.blob);
                continue;
            }
            if (r.pending.empty()) r.first_pending = s.now_;
            r.pending.push_back(it);
            ++s.waiting_;
        }
        if (!r.pending.empty() && !r.listed) {
            r.listed = true;
            s.dirty_.push_back(&r);
        }
    }
    delete job;
}

void ChunkStore::tick(u64 now) {
    now_ = now;
    if (pipeline_) pipeline_->tick(now);
    for (usize i = 0; i < dirty_.size();) {
        Region& r = *dirty_[i];
        if (r.pending.empty()) {  // written, or taken by a write that is under way
            r.listed = false;
            dirty_[i] = dirty_.back();
            dirty_.pop_back();
            continue;
        }
        ++i;
        if (r.writing || now < r.retry_at) continue;
        if (!flush_ && !r.urgent && now - r.first_pending < kWriteDelay && r.pending.size() < kWriteAtOnce) continue;
        switch (r.state) {
            case Region::kNone:
            case Region::kClosed: start_open(r, true); break;
            case Region::kOpening: break;
            case Region::kOpen: start_write(r); break;
            case Region::kFailed:
                LOG_ERROR("%s: %zu chunk(s) are not saved", path_of(r).c_str(), r.pending.size());
                for (const Item& it : r.pending) release(it.blob);
                waiting_ -= r.pending.size();
                r.pending.clear();
                r.urgent = false;
                break;
        }
    }
    if (flush_ && waiting_ == 0) flush_ = false;
    if (now % 200 == 0) {
        for (auto& [key, r] : regions_) {
            if (r->state != Region::kOpen || r->readers || r->writing || !r->pending.empty() || !r->in_flight.empty()) continue;
            if (now - r->last_used < kCloseAfter) continue;
            delete r->file;
            r->file = nullptr;
            r->index.reset();
            r->state = Region::kClosed;
        }
    }
    begin_loads();  // (what had arrived may have been taken since)
}

}  // namespace world
