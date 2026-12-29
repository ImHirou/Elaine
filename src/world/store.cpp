// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/store.hpp"

#include <algorithm>
#include <atomic>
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

// What a chunk of cells is made of, the second time a worker has it.
struct ChunkStore::Around {
    std::vector<u8> bytes;  // its own
    struct One {            // ...and where those of each chunk around it are: nowhere, of one that nothing is kept of
        Region* region = nullptr;
        base::File fd = base::kNoFile;
        RegionEntry entry = {};
        Blob* blob = nullptr;
    } of[8];
    static i32 dx(u32 i) { return static_cast<i32>(i < 4 ? i : i + 1) % 3 - 1; }
    static i32 dz(u32 i) { return static_cast<i32>(i < 4 ? i : i + 1) / 3 - 1; }
};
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
    std::unique_ptr<Around> around = {};
    // Of one that could not be read: whether its bytes may be written over, and the file they are in, or none; how many there
    // are.
    bool aside = false, unknown = false, may_put_aside = false;
    std::string aside_name = {};
    usize aside_bytes = 0;
};
struct ChunkStore::OpenJob {
    ChunkStore* store;
    Region* region;
    std::string path;
    bool create, writes;
    bool fresh;  // nothing was known of a file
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

struct ChunkStore::SyncJob {
    ChunkStore* store;
    struct Open {
        Region* region;
        base::File fd;
        std::string error;
    };
    std::vector<Open> files;
};

struct ChunkStore::AsideJob {
    ChunkStore* store;
    i32 cx, cz;
    std::string path;
    std::vector<u8> bytes;
    bool ok = false;
};

namespace {

// 1, 10, 100...: how often a line is worth saying again that says "so many by now".
bool worth_saying(u32 n) {
    while (n >= 10 && n % 10 == 0) n /= 10;
    return n == 1;
}

// `unreadable/<what>.<x>.<z>.<checksum>` in the directory of the regions: the same bytes have one name.
std::string aside_path(const std::string& dir, i32 cx, i32 cz, const char* what, std::span<const u8> bytes) {
    char sum[16];
    std::snprintf(sum, sizeof sum, "%08x", crc32_of(bytes));
    return dir + "/unreadable/" + what + "." + std::to_string(cx) + "." + std::to_string(cz) + "." + sum;
}

// On a worker. The file is there, whole and on the disk - or was already -, before anybody is told that it is.
bool write_aside(const std::string& path, std::span<const u8> bytes) {
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) return true;
    // (Two workers may be handed the same bytes at once: each writes a file of its own, and the later takes the place of its
    // like.)
    static std::atomic<u32> count{0};
    const std::string folder = std::filesystem::path(path).parent_path().string(),
                      beside = path + "." + std::to_string(count.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
    std::filesystem::create_directories(folder, ec);
    const base::File f = base::open_file(beside.c_str(), base::kOpenWrite | base::kOpenCreate | base::kOpenTruncate);
    if (f == base::kNoFile) return false;
    const bool whole = base::pwrite_all(f, bytes.data(), bytes.size(), 0) && base::sync_file(f);
    base::close_file(f);
    if (whole && base::replace_file(beside.c_str(), path.c_str())) return base::sync_folder(folder.c_str()), true;
    base::remove_file(beside.c_str());
    return false;
}

// A region's file, by what it is called (path_of).
bool is_region(const std::filesystem::directory_entry& entry, i32& rx, i32& rz) {
    const std::string name = entry.path().filename().string();
    int used = 0;
    return std::sscanf(name.c_str(), "r.%d.%d.rgn%n", &rx, &rz, &used) == 2 && static_cast<usize>(used) == name.size();
}

}  // namespace

bool has_regions(const std::string& dir) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (i32 rx, rz; is_region(*it, rx, rz)) return true;
    return false;
}

ChunkStore::ChunkStore(base::Workers& workers, const Layout& layout, ChunkGenerator& gen, std::string dir, bool sync, bool writes)
    : workers_(workers), layout_(layout), gen_(gen), dir_(std::move(dir)), sync_(sync), writes_(writes) {
    if (gen_.staged()) pipeline_ = std::make_unique<GenPipeline>(workers_, gen_, &made, this, layout_.sections);
    if (dir_.empty()) return;
    std::error_code ec;
    if (writes_) std::filesystem::create_directories(dir_, ec);
    if (ec) {
        LOG_ERROR("cannot make %s: %s - the world will not be saved", dir_.c_str(), ec.message().c_str());
        ++failures_;
    }
    // The regions that exist: asked of the directory once, so that a chunk of a region that has no
    // file is known to be the generator's without touching the disk.
    for (std::filesystem::directory_iterator it(dir_, ec), end; !ec && it != end; it.increment(ec))
        if (i32 rx = 0, rz = 0; is_region(*it, rx, rz)) region(rx, rz).state = Region::kClosed;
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

// Its bytes are here and are not enough. The tables of the regions around are opened first, one behind the other: there are up to
// three more of them, and nobody holds anything meanwhile.
void ChunkStore::look_around(LoadJob* job) {
    for (u32 i = 0; i < 8; ++i) {
        Region* r = find_region((job->cx + Around::dx(i)) >> 5, (job->cz + Around::dz(i)) >> 5);
        if (!r || (r->state != Region::kClosed && r->state != Region::kOpening)) continue;
        job->at = LoadJob::kTable;
        r->waiting.push_back(job);
        if (r->state == Region::kClosed) start_open(*r, false);
        return;
    }
    for (u32 i = 0; i < 8; ++i) {
        const i32 x = job->cx + Around::dx(i), z = job->cz + Around::dz(i);
        Around::One& one = job->around->of[i];
        if (UNLIKELY(!writes_))
            if (const auto it = kept_.find(key_of(x, z)); it != kept_.end()) one.blob = it->second.blob;
        Region* r = find_region(x >> 5, z >> 5);
        if (r && !one.blob) {
            const u16 index = local_of(x, z);
            one.blob = find(r->pending, index);
            if (!one.blob) one.blob = find(r->in_flight, index);
            if (!one.blob && r->state == Region::kOpen && r->index[index].sector) {
                one.region = r;
                one.fd = r->file->fd;
                one.entry = r->index[index];
                ++r->readers;
                r->last_used = now_;
            }
        }
        if (one.blob) ++one.blob->refs;
    }
    job->at = LoadJob::kOut;
    job->may_put_aside = aside_ < kMostAside && aside_bytes_ < kMostAsideBytes;
    ++jobs_;
    workers_.submit({&load_work, &load_done, this, job, 0, 0, 0, 0}, 2);
}

void ChunkStore::hand_out(LoadJob* job) {
    if (pipeline_ && !job->region && !job->blob) {  // nothing to read after all
        --begun_;
        return await_made(job);
    }
    job->at = LoadJob::kOut;
    job->may_put_aside = aside_ < kMostAside && aside_bytes_ < kMostAsideBytes;
    ++jobs_;
    workers_.submit({&load_work, &load_done, this, job, 0, 0, 0, 0}, 2);
}

// The chunk has everything but its blocks - all that was read of it, or, of one of which nothing is
// kept, nothing: load_chunk then only says what the chunk is to be. The pipeline is asked for them, and
// made() goes on.
void ChunkStore::await_made(LoadJob* job) {
    if (!job->out) {
        job->out = LoadedChunk::make(layout_.sections);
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
    CellsAround cells;
    if (UNLIKELY(job->around != nullptr)) {
        bytes = job->around->bytes;
        for (u32 i = 0; i < 8; ++i) {
            const Around::One& one = job->around->of[i];
            std::span<const u8> its;
            std::string ignored;  // (whoever asks for that chunk is told of it)
            if (one.blob)
                its = {one.blob->data(), one.blob->len};
            else if (one.region && region_read(one.fd, one.entry, raw, ignored))
                its = raw;
            if (!its.empty())
                cells_from(its, Around::dx(i), Around::dz(i), job->cx, job->cz, s.layout_, s.gen_.seed_of_zoom, cells);
        }
    } else if (job->blob) {
        bytes = {job->blob->data(), job->blob->len};
    } else if (job->region) {
        if (region_read(job->fd, job->entry, raw, job->error)) bytes = raw;
    }
    if (UNLIKELY(has_cells(bytes)) && !job->around) {
        job->around = std::make_unique<Around>();
        job->around->bytes.assign(bytes.begin(), bytes.end());
        return;
    }
    LoadedChunk* lc = LoadedChunk::make(s.layout_.sections);
    if (job->error.empty() && load_chunk(bytes, job->cx, job->cz, s.layout_, s.gen_, *lc, job->error, &cells)) {
        // Made of nine: it is written, and never is again - whatever comes to lie beside it, its blocks have their biomes. (But
        // what a file has that the world is not high enough for would be gone with that; and who writes nothing reads it as well
        // another time.)
        if (UNLIKELY(job->around != nullptr) && s.writes_ && !lc->other_height) lc->chunk.dirty = true;
        job->out = lc;
        return;
    }
    // What is on disk for it cannot be read. The world goes on with what the generator makes there, and what there was is kept.
    if (s.writes_) s.keep_unread(*job, bytes);
    delete lc;
    lc = LoadedChunk::make(s.layout_.sections);
    std::string ignored;
    load_chunk({}, job->cx, job->cz, s.layout_, s.gen_, *lc, ignored);
    job->out = lc;
}

// On the worker that found that a chunk cannot be read. `bytes`: what the chunk inflated to, if it did.
void ChunkStore::keep_unread(LoadJob& job, std::span<const u8> bytes) const {
    job.unknown = of_unknown_version(bytes);
    if (job.unknown || !job.may_put_aside) return;
    std::vector<u8> stored;
    std::string ignored;
    const char* what = "chunk";
    if (bytes.empty()) {  // (deflated, as the region has them: whoever wants them back looks at what is wrong with that)
        if (!job.region || !region_stored(job.fd, job.entry, stored, ignored)) return;
        bytes = stored;
        what = "chunk-deflated";
    }
    const std::string path = aside_path(dir_, job.cx, job.cz, what, bytes);
    if (!write_aside(path, bytes)) return;
    job.aside = true;
    job.aside_name = path;
    job.aside_bytes = bytes.size();
}

// ...and that is said, in a line for the first of each kind and for every tenfold of it.
void ChunkStore::not_read(LoadJob& job) {
    if (!writes_) {
        LOG_ERROR("chunk %d, %d cannot be read (%s): generated anew", job.cx, job.cz, job.error.c_str());
        return;
    }
    if (job.aside) {
        ++aside_;
        aside_bytes_ += job.aside_bytes;
        if (worth_saying(aside_))
            LOG_ERROR("chunk %d, %d cannot be read (%s): generated anew. What it was is %s (%u in that folder since the start)",
                      job.cx, job.cz, job.error.c_str(), job.aside_name.c_str(), aside_);
        return;
    }
    if (left_.contains(key_of(job.cx, job.cz))) return;
    leave(job.cx, job.cz);
    if (!job.unknown) {
        LOG_ERROR(
            "chunk %d, %d cannot be read (%s), nor put aside: it is left as it is in %s. What stands there is made anew, and "
            "nothing "
            "that is done there is kept",
            job.cx, job.cz, job.error.c_str(), dir_.c_str());
        return;
    }
    ++unknown_;
    if (worth_saying(unknown_))
        LOG_ERROR(
            "chunk %d, %d is of a version of the game that this server does not know: it is left as it is in %s, for a server of "
            "that "
            "version. What stands there meanwhile is made anew, and nothing that is done there is kept (%u chunks by now)",
            job.cx, job.cz, dir_.c_str(), unknown_);
}

void ChunkStore::leave(i32 cx, i32 cz) { left_.insert(key_of(cx, cz)); }

void ChunkStore::put_aside(i32 cx, i32 cz, const char* what, std::span<const u8> bytes) {
    if (!persistent() || !writes_) return;
    if (aside_ >= kMostAside || aside_bytes_ >= kMostAsideBytes) return leave(cx, cz);
    ++aside_;
    aside_bytes_ += bytes.size();
    auto* job = new AsideJob{this, cx, cz, aside_path(dir_, cx, cz, what, bytes), {bytes.begin(), bytes.end()}};
    LOG_ERROR("chunk %d, %d: what its %s were is %s", cx, cz, what, job->path.c_str());
    ++jobs_;
    ++asides_out_;
    workers_.submit({&aside_work, &aside_done, this, job, 0, 0, 0, 0});
}

void ChunkStore::aside_work(base::Task& t) {
    auto* job = static_cast<AsideJob*>(t.data);
    job->ok = write_aside(job->path, job->bytes);
}

void ChunkStore::aside_done(base::Task& t) {
    auto* job = static_cast<AsideJob*>(t.data);
    ChunkStore& s = *job->store;
    --s.jobs_;
    --s.asides_out_;
    if (!job->ok) {
        ++s.failures_;
        LOG_ERROR("%s cannot be written: chunk %d, %d is left as it is in its file, and nothing that is done there is kept",
                  job->path.c_str(), job->cx, job->cz);
        s.leave(job->cx, job->cz);
        // (What was saved of it meanwhile waits: nothing was written while this was out.)
        if (Region* r = s.find_region(job->cx >> 5, job->cz >> 5)) {
            std::erase_if(r->pending, [&](const Item& it) {
                if (it.index != local_of(job->cx, job->cz)) return false;
                s.release(it.blob);
                --s.waiting_;
                return true;
            });
            if (r->pending.empty()) r->oldest = kNoSave;
        }
    }
    delete job;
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
    if (UNLIKELY(job->around != nullptr)) {
        for (Around::One& one : job->around->of) {
            if (one.region) --one.region->readers;
            if (one.blob) s.release(one.blob);
            one = {};
        }
    }
    const auto it = s.coming_.find(key_of(job->cx, job->cz));
    if (UNLIKELY(it == s.coming_.end() || it->second != job)) {
        // Forgotten while the worker had it - and asked for again since, it may be: then another is on its way.
        delete job->out;
        delete job;
        return s.begin_loads();
    }
    if (UNLIKELY(!job->out)) {  // (a chunk of cells)
        ++s.begun_;
        s.look_around(job);
        return s.begin_loads();
    }
    if (UNLIKELY(!job->error.empty())) s.not_read(*job);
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
    const bool fresh = r.state == Region::kNone;
    r.state = Region::kOpening;
    r.want_create = create;
    auto* job = new OpenJob{this, &r, path_of(r), create, writes_, fresh, nullptr, false, {}};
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
        } else if (job->fresh) {
            // There is no such file, and none can be made now - the disk is full, it may be: what waits for it waits on.
            r.state = Region::kNone;
            r.retry_at = s.now_ + kRetryAfter;
            ++s.failures_;
            LOG_ERROR("%s - %zu chunk(s) wait to be written again", job->error.c_str(), r.pending.size());
        } else {
            // A region that cannot be read is not written either: whatever is in it stays as it is.
            r.state = Region::kFailed;
            ++s.failures_;
            LOG_ERROR("%s - its chunks are generated anew and will not be saved", job->error.c_str());
        }
    }
    std::vector<LoadJob*> waiting;
    waiting.swap(r.waiting);
    for (LoadJob* load : waiting) {
        if (UNLIKELY(load->dropped)) {
            --s.begun_;
            delete load;
        } else if (UNLIKELY(load->around != nullptr)) {
            s.look_around(load);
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
    if (UNLIKELY(!left_.empty()) && left_.contains(key_of(cx, cz))) return;
    auto* blob = static_cast<Blob*>(std::malloc(sizeof(Blob) + bytes.size()));
    if (UNLIKELY(!blob)) std::abort();
    blob->refs = 1;
    blob->len = static_cast<u32>(bytes.size());
    copy_bytes(blob->data(), bytes.data(), bytes.size());
    if (UNLIKELY(!writes_)) return keep(cx, cz, blob);
    Region& r = region(cx >> 5, cz >> 5);
    r.last_used = now_;
    const u16 index = local_of(cx, cz);
    ++saves_;
    for (Item& it : r.pending) {
        if (it.index != index) continue;
        release(it.blob);
        it.blob = blob;  // (its `save` stays: these bytes are what that one waits for as well)
        return;
    }
    wait_again(r, {index, blob, saves_});
}

// Into what waits for its region.
void ChunkStore::wait_again(Region& r, const Item& it) {
    if (r.pending.empty()) r.first_pending = now_;
    r.pending.push_back(it);
    r.oldest = std::min(r.oldest, it.save);
    ++waiting_;
    if (!r.listed) {
        r.listed = true;
        dirty_.push_back(&r);
    }
}

u64 ChunkStore::flush() {
    flush_to_ = saves_;
    for (Region* r : dirty_) r->retry_at = 0;
    if (!sync_ && persistent() && writes_) sync_wanted_ = true;
    return flush_to_;
}

bool ChunkStore::all_written(u64 mark) const {
    for (const Region* r : dirty_)
        if (r->oldest <= mark) return false;
    for (const Region* r : writing_)
        if (r->oldest_out <= mark) return false;
    return true;
}

bool ChunkStore::flushed(u64 mark) const { return !sync_wanted_ && !syncing_ && all_written(mark); }

// Of a store whose writes are left to the kernel: the files that are open are synced behind a flush. (One that was closed since
// nobody has written to for a minute, and what was, the kernel has written by then.)
void ChunkStore::start_sync() {
    sync_wanted_ = false;
    auto* job = new SyncJob{this, {}};
    for (auto& [key, r] : regions_)
        if (r->state == Region::kOpen) {
            ++r->readers;  // (it stays open)
            job->files.push_back({r, r->file->fd, {}});
        }
    if (job->files.empty()) return delete job;
    syncing_ = true;
    ++jobs_;
    workers_.submit_long({&sync_work, &sync_done, this, job, 0, 0, 0, 0}, static_cast<u32>(4 * job->files.size()));
}

void ChunkStore::sync_work(base::Task& t) {
    for (SyncJob::Open& f : static_cast<SyncJob*>(t.data)->files)
        if (!base::sync_file(f.fd)) f.error = base::file_error();
}

void ChunkStore::sync_done(base::Task& t) {
    auto* job = static_cast<SyncJob*>(t.data);
    ChunkStore& s = *job->store;
    --s.jobs_;
    s.syncing_ = false;
    for (const SyncJob::Open& f : job->files) {
        --f.region->readers;
        if (f.error.empty()) continue;
        ++s.failures_;
        LOG_ERROR("%s cannot be synced: %s", s.path_of(*f.region).c_str(), f.error.c_str());
    }
    delete job;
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
    writing_.push_back(&r);
    auto* job = new WriteJob{this, &r, r.file, {}, sync_ || r.oldest <= flush_to_, false, {}};
    r.oldest_out = std::exchange(r.oldest, kNoSave);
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
    r.oldest_out = kNoSave;
    std::erase(s.writing_, &r);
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
        ++s.failures_;
        r.retry_at = s.now_ + kRetryAfter;
        for (const Item& it : job->items) {
            std::erase_if(r.in_flight, [&](const Item& o) {
                if (o.blob != it.blob) return false;
                s.release(o.blob);
                return true;
            });
            const auto newer =
                std::find_if(r.pending.begin(), r.pending.end(), [&](const Item& o) { return o.index == it.index; });
            if (newer != r.pending.end()) {
                newer->save = std::min(newer->save, it.save);
                r.oldest = std::min(r.oldest, it.save);
                s.release(it.blob);
                continue;
            }
            s.wait_again(r, it);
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
        if (r.writing || now < r.retry_at || UNLIKELY(asides_out_ != 0)) continue;
        if (!flush_ && r.oldest > flush_to_ && !r.urgent && now - r.first_pending < kWriteDelay &&
            r.pending.size() < kWriteAtOnce)
            continue;
        switch (r.state) {
            case Region::kNone:
            case Region::kClosed: start_open(r, true); break;
            case Region::kOpening: break;
            case Region::kOpen: start_write(r); break;
            case Region::kFailed:
                LOG_ERROR("%s cannot be read, and is left as it is: %zu chunk(s) are not saved", path_of(r).c_str(),
                          r.pending.size());
                ++failures_;
                r.oldest = kNoSave;
                for (const Item& it : r.pending) release(it.blob);
                waiting_ -= r.pending.size();
                r.pending.clear();
                r.urgent = false;
                break;
        }
    }
    if (flush_ && waiting_ == 0) flush_ = false;
    if (UNLIKELY(sync_wanted_) && !syncing_ && all_written(flush_to_)) start_sync();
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
