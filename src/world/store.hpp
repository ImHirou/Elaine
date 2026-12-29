// SPDX-License-Identifier: GPL-3.0-or-later
// ChunkStore: where chunks come from and where they go - the region files of a dimension, what is
// on its way into them, and the generator for everything that was never saved.
//
// Owned by the tick thread, which is the only thread that knows anything about the files: which
// regions exist, where each chunk is in its file (a copy of every open region's table), what is
// waiting to be written. Workers are handed finished questions - "read these bytes of this file
// and make a chunk of them", "write these chunks to this region" - and hand back the answers
// through base::Workers. Nothing is locked and nothing is shared:
//
//   load     the chunk's entry is looked up here; a worker reads, inflates and decodes (or runs
//            the generator, when there is no entry). A region whose table has not been read yet
//            is opened first, by a worker, and the loads wait for it. So many are begun at a time
//            (kLoadsAtOnce) and the others wait here for their turn: one that nobody wants any
//            more by then is never begun.
//   save     the chunk's bytes are kept here (`pending`) until its region is written: once it has
//            been waiting five seconds, or holds 256 chunks, or flush() says so. One write per
//            region at a time; the job owns the RegionFile (table and sector bitmap) while it
//            runs and hands the new table back.
//   cells    a chunk whose file has the biomes of its cells of four blocks, as 26.3 wrote them, is made of nine: its worker hands
//   its
//            bytes back, and is asked once more with where those of the eight chunks around it are (LoadJob::around). Once: the
//            chunk that comes of it has its blocks' biomes, and is written.
//   between  a chunk that is asked for while its bytes wait or are being written is decoded from
//            those bytes - they are newer than the file.
//   kept     a store that writes nothing (`writes` false: a world that is run and not changed, by many servers at once it may be)
//            keeps what is saved for as long as it runs (`kept_`): the chunk is read from those bytes when it is asked for again.
//            Of all of them the kMostKept bytes that were saved last.
//   unread   what cannot be read is somebody's all the same, and is not written over before it is kept: the bytes of a chunk that
//   is
//            broken, or a part of one (put_aside), go into a file of their own first, in `unreadable/` beside the regions. A
//            chunk of a version of the game that this server does not know is whole: it stays where it is, for a server of that
//            version, and is not saved here (`left_`) - nor is one whose bytes could not be put aside.
//   made     a generator that makes chunks in stages has its own way through the workers
//            (world/gen_pipeline.hpp): a chunk whose blocks are its to make waits here, with
//            whatever else was read of it, until they come.
#pragma once

#include <deque>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/workers.hpp"
#include "world/chunk_io.hpp"
#include "world/gen_pipeline.hpp"
#include "world/region.hpp"

namespace world {

// Whether any chunk was ever kept in that directory: whether a region's file is in it.
bool has_regions(const std::string& dir);

class ChunkStore {
  public:
    // `dir`: the directory of the dimension's region files, made if it is not there. Empty:
    // nothing is kept, every chunk is the generator's and save() must not be called.
    // `sync`: fdatasync around every header switch (see world/region.hpp). Without `writes` nothing in the directory is made,
    // written or opened for that.
    ChunkStore(base::Workers& workers, const Layout& layout, ChunkGenerator& gen, std::string dir, bool sync, bool writes = true);
    ~ChunkStore();
    ChunkStore(const ChunkStore&) = delete;
    ChunkStore& operator=(const ChunkStore&) = delete;

    bool persistent() const { return !dir_.empty(); }
    bool writes() const { return writes_; }
    // Of a store that writes nothing: how much it keeps of what was saved, and how much at the most. (A chunk of terrain is some
    // tens of kilobytes: this is a map of eighty by eighty chunks. What is saved is a chunk that was changed, or made since the
    // server runs, or that has anybody in it - Game::save_chunk -: a walk past animals is a part of it. Of more than that what
    // was saved first is let go of: it is as the disk has it, or is made again.)
    static constexpr usize kMostKept = usize{256} << 20;
    usize kept_bytes() const { return kept_bytes_; }
    void set_most_kept(usize bytes) { most_kept_ = bytes; }  // (tests)
    bool keeps(i32 cx, i32 cz) const {
        return kept_.contains(static_cast<u64>(static_cast<u32>(cx)) << 32 | static_cast<u32>(cz));
    }

    // Ask for the chunk at (cx, cz). It arrives in loaded() after a later Workers::poll(). The
    // caller asks once and waits: there is no second request for a chunk that is on its way.
    // Chunks arrive in the order they were asked for, whichever worker was done first: what the
    // world makes of them (the light engine's bookkeeping depends on which of two neighbours
    // came first) is then the same on every run, with any number of workers.
    void load(i32 cx, i32 cz);
    // Nobody wants the chunk that was asked for any more. True: it will not arrive, and can be asked
    // for again - it was still waiting to be read or made, and what was to be made for it alone is
    // left; or a worker reads it, and what comes back is thrown away. False: it is here or made, and arrives.
    // `unmade_only`: nothing but a chunk that waits for its blocks is given up, for the caller to
    // ask for it anew: its turn is then that of now.
    bool forget(i32 cx, i32 cz, bool unmade_only = false);
    // The chunks that have arrived; the caller takes them out and deletes each when done with it.
    std::vector<LoadedChunk*>& loaded() { return loaded_; }
    // Begin the loads that wait, as far as there is room: done by tick(), and by whatever comes back
    // from a worker. For a caller that takes what is in loaded() and waits for more.
    void begin_loads();
    // How many loads are begun - with a worker, or waiting for the table of their region - or are in
    // loaded() and were not taken yet, before the next has to wait: a quarter of what the way to one
    // worker holds (base::Workers::submit: a thread that hands over more than all of it stands still),
    // and more than a tick takes into the world. Chosen without a measurement.
    //
    // That is no bound on the chunks that are here. One that is done waits for those that were asked for
    // before it (ring_), and is not counted: what the generator makes in stages never was in the queue, so
    // a thousand of those could wait for one load that for their number was never begun. (Somebody wanted
    // each of them, and they are what the world holds a moment later.)
    static constexpr usize kLoadsAtOnce = 1024;
    // What makes the chunks of a generator that works in stages, or none.
    GenPipeline* generation() { return pipeline_.get(); }
    // Nothing more is made or begun to be read from here on: the server stops. Chunks that wait for
    // that never arrive.
    void stop_generation() {
        stopped_ = true;
        if (pipeline_) pipeline_->stop();
    }
    bool stopped() const { return stopped_; }

    // Keep these bytes (encode_chunk's) as the chunk at (cx, cz); they replace what was waiting.
    void save(i32 cx, i32 cz, std::span<const u8> bytes);

    // These bytes, `what` of the chunk at (cx, cz), are none that this server can read all of: they are kept in a file of their
    // own before the chunk is written without them. The same bytes are kept once.
    void put_aside(i32 cx, i32 cz, const char* what, std::span<const u8> bytes);
    // So much at the most, in files and in bytes, since the server started; of what is more the chunk is left as it is.
    static constexpr u32 kMostAside = 4096;
    static constexpr usize kMostAsideBytes = usize{256} << 20;

    // Whatever was saved of that chunk is in its file: nothing of it waits, or is with a worker. (True as well of a region that
    // cannot be opened: what is saved there is dropped, tick() says so in the log, and nobody is to wait for it.)
    bool written(i32 cx, i32 cz);
    // What waits for that chunk's region is written with the next tick() that can, not when it has waited its five seconds.
    void hurry(i32 cx, i32 cz);

    // Once a tick: start the writes that are due, close the regions nobody has used for a minute.
    void tick(u64 now);
    // Everything that was saved up to now - of chunks that have left as well - is written as soon as its region can be, and what
    // could not be written before is tried again with it; and it is synced, `sync` or not. (`/save-all flush`.) What it returns
    // is what flushed() is asked about.
    u64 flush();
    // Is all of that on the disk? (Or was it tried, and went wrong: `failures` is another than it was.)
    bool flushed(u64 mark) const;
    // How many times something could not be written since the server started: what, and why, is in the log.
    u32 failures() const { return failures_; }
    // Everything that waits is written, and waited for - or cannot be (shutdown). The caller's thread sleeps.
    void finish();
    // Anything waiting to be written, or any job out with a worker.
    bool busy() const { return jobs_ != 0 || waiting_ != 0; }
    usize waiting() const { return waiting_; }
    u64 chunks_written() const { return written_; }
    // The chunks that the files have, the nearest of (cx, cz) first and at the most so many: for whoever looks for one as a world
    // is opened. The tables of the regions are read here and now.
    std::vector<std::pair<i32, i32>> nearest_in_files(i32 cx, i32 cz, usize most) const;
    // Regions something is known of: those that have a file, or are about to. (Tests.)
    usize regions() const { return regions_.size(); }

  private:
    struct Blob {  // a chunk's bytes; counted on the tick thread, read by the jobs that hold it
        u32 refs;
        u32 len;
        u8* data() { return reinterpret_cast<u8*>(this + 1); }
    };
    struct Item {
        u16 index;
        Blob* blob;
        u64 save;  // the how-manieth save() it is of (saves_) - the first that is not on the disk, where a later one took its
                   // place
    };
    static constexpr u64 kNoSave = ~u64{0};
    struct Kept {  // what was saved in a store that writes nothing, of a chunk
        Blob* blob = nullptr;
        std::list<u64>::iterator at;  // its place in kept_order_
    };
    static constexpr usize kKeptOverhead = 160;  // of each, beside its bytes: the tables below, and what the heap takes
    void keep(i32 cx, i32 cz, Blob* blob);
    struct LoadJob;
    struct Around;
    struct Region {
        enum State : u8 { kNone, kClosed, kOpening, kOpen, kFailed };
        i32 rx = 0, rz = 0;
        State state = kNone;
        bool writing = false;
        bool listed = false;       // in dirty_
        bool want_create = false;  // the open that is under way may make the file
        bool urgent = false;       // hurry(): what is pending does not wait for more
        u32 readers = 0;           // jobs that read its file, or sync it
        u64 oldest = kNoSave;      // the least Item::save of `pending`...
        u64 oldest_out = kNoSave;  // ...and of `in_flight`
        RegionFile* file = nullptr;
        std::unique_ptr<RegionEntry[]> index;  // the file's table, while it is open: kRegionChunks of them, 16 KiB
        std::vector<Item> pending, in_flight;
        std::vector<LoadJob*> waiting;  // loads that wait for the table
        u64 first_pending = 0, last_used = 0, retry_at = 0;
    };
    struct OpenJob;
    struct WriteJob;
    struct SyncJob;
    struct AsideJob;

    Region& region(i32 rx, i32 rz);
    Region* find_region(i32 rx, i32 rz);
    std::string path_of(const Region& r) const;
    bool nothing_kept(i32 cx, i32 cz);
    void begin(LoadJob* job);
    void read_known(Region& r, LoadJob* job);
    void look_around(LoadJob* job);
    void hand_out(LoadJob* job);
    void drop_queued(LoadJob* job);
    void keep_unread(LoadJob& job, std::span<const u8> bytes) const;
    void not_read(LoadJob& job);
    void leave(i32 cx, i32 cz);
    void start_open(Region& r, bool create);
    void start_write(Region& r);
    void wait_again(Region& r, const Item& it);
    bool all_written(u64 mark) const;
    void start_sync();
    static Blob* find(std::vector<Item>& items, u16 index);
    void release(Blob* b);
    void arrive(u64 seq, LoadedChunk* chunk);
    void await_made(LoadJob* job);
    static void made(void* ctx, i32 cx, i32 cz, GenChunk* chunk);

    static void load_work(base::Task& t);
    static void load_done(base::Task& t);
    static void open_work(base::Task& t);
    static void open_done(base::Task& t);
    static void write_work(base::Task& t);
    static void write_done(base::Task& t);
    static void sync_work(base::Task& t);
    static void sync_done(base::Task& t);
    static void aside_work(base::Task& t);
    static void aside_done(base::Task& t);

    base::Workers& workers_;
    Layout layout_;
    ChunkGenerator& gen_;
    std::string dir_;
    bool sync_, writes_;
    bool flush_ = false, forgot_ = false;
    bool held_ = false, stopped_ = false;  // no load is begun: for the length of finish(); for good
    u64 now_ = 0;
    u32 jobs_ = 0;
    usize waiting_ = 0;
    u64 written_ = 0;
    u64 saves_ = 0, flush_to_ = 0;  // how many times save() was called; as many as that were there at the last flush()
    u32 failures_ = 0;
    std::unordered_set<u64> left_;  // chunks that are not saved, by place
    u32 aside_ = 0, unknown_ = 0;   // files made in `unreadable/`; chunks of a version that is not known
    usize aside_bytes_ = 0;
    u32 asides_out_ = 0;                          // ...that a worker makes: nothing is written meanwhile
    bool sync_wanted_ = false, syncing_ = false;  // of a flush where the writes themselves do not sync
    std::vector<Region*> writing_;                // regions with a write out
    std::unordered_map<u64, Region*> regions_;    // looked at once per chunk loaded or saved, never per tick
    std::vector<Region*> dirty_;                  // regions with something pending
    // Of a store that writes nothing, by place: looked at once a chunk that is loaded or saved. And their places in the order
    // they were saved in, one that is saved again behind the others.
    std::unordered_map<u64, Kept> kept_;
    std::list<u64> kept_order_;
    usize kept_bytes_ = 0, most_kept_ = kMostKept;
    std::vector<LoadedChunk*> loaded_;
    // The requests that have not been handed on, by their number: a ring, each place taken when
    // its chunk is done (or will never be: forgotten) and waiting for the ones asked for earlier.
    struct Arrival {
        LoadedChunk* chunk = nullptr;
        bool here = false;
    };
    std::vector<Arrival> ring_;
    u64 asked_ = 0, handed_ = 0;  // requests so far; of them, how many are in loaded_ or were
    std::unique_ptr<GenPipeline> pipeline_;
    // The chunks that were asked for and have not come, by place - looked at a few times a chunk, never
    // per tick - and those of them that have yet to be begun, in the order they were asked for.
    std::unordered_map<u64, LoadJob*> coming_;
    std::deque<LoadJob*> queue_;
    usize begun_ = 0;    // loads that are with a worker or wait for a table
    usize dropped_ = 0;  // of those in queue_, the ones nobody wants any more
};

}  // namespace world
