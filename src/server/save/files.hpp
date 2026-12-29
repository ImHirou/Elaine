// SPDX-License-Identifier: GPL-3.0-or-later
// Files: the small files of a world - a player's, world.json, a map's - read and written by workers,
// and what their owner knows about them in between.
//
// A file is written whole and beside its place, then moved there (temporary_name, rename): what a
// reader finds is one write or another, never part of one. One write of a file is out at a time;
// what is written while it is out waits, and only the latest of it. Until its last write has come
// back a file is answered from memory - a player who leaves and is back the next tick, or who logs
// in from another place, gets what it had, not what the disk still says. So is one that could not be
// written: what it was to hold is kept, for whoever tries again (retry).
//
// The owner is one thread - the hub, for the players' files and world.json (server/hub.hpp); a game,
// for its maps: it calls everything here, and `done` runs on it - from Workers::poll(), or from
// read() itself when the bytes are still in memory.
#pragma once

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "base/workers.hpp"

namespace server {

// Beside `path`, and of this process alone: two servers may write one file - the lists of who may come in, where they run in one
// directory -, and what is moved into its place is then one's or the other's, whole. (One that is killed in between leaves it
// lying.)
std::string temporary_name(const std::string& path);

class Files {
  public:
    // `found` false: there is no such file - or it could not be read, which the log says, and read_failed() while this runs.
    using Done = void (*)(void* ctx, u64 tag, std::span<const u8> bytes, bool found);
    bool read_failed() const { return read_failed_; }

    // `sync`: a write is on the disk (fdatasync) before it takes its file's place. Without `writes` nothing that is written gets
    // there: files of a world that is only read (elaine.json: saving.world).
    Files(base::Workers& workers, bool sync, bool writes = true) : workers_(workers), sync_(sync), writes_(writes) {}
    ~Files() { finish(); }
    Files(const Files&) = delete;
    Files& operator=(const Files&) = delete;

    void read(const std::string& path, void* ctx, u64 tag, Done done);
    void write(const std::string& path, std::span<const u8> bytes);
    // Wait until everything written is where it belongs, and every read has been answered.
    void finish();
    u32 busy() const { return jobs_; }

    // ---- for `/save-all flush`, which waits for no more than what was written when it was asked for
    // How many times write() has been called...
    u64 written() const { return asked_; }
    // ...and is all of what was written by then where it belongs? (Or was it tried, and went wrong: `failures` is another.)
    bool settled(u64 mark) const {
        for (const auto& [path, e] : writing_)
            if (e.out <= mark) return false;
        return true;
    }
    // How many writes went wrong since the server started: which, and why, is in the log.
    u32 failures() const { return failures_; }
    // What could not be written and was not written anew since is written again.
    void retry();
    // While it holds every write is synced, `sync` or not.
    void sync_all(bool on) { sync_all_ = on; }

    // Whether the last write of it that came back did not reach the disk: said once. (For whoever writes a file only where
    // something changed: what is written at every autosave is tried again by itself.)
    // What it was to hold is given up with that.
    bool failed(const std::string& path) { return !failed_.empty() && failed_.erase(path) != 0; }

    // A file larger than this is not one of ours: a player's holds 46 stacks, each of at most
    // item::kMaxPatchBytes.
    static constexpr usize kMaxSize = 64u << 20;

  private:
    struct Entry {
        std::vector<u8> latest;  // what the file holds once its writes are through
        bool stale = false;      // `latest` is newer than the write that is out
        u64 out = 0;             // the how-manieth write() is out - of several that became one, the first
        u64 next = 0;            // ...and of `latest`, while that is newer
    };
    struct ReadJob;
    struct WriteJob;
    void start_write(const std::string& path, const Entry& e);
    static void read_work(base::Task& t);
    static void read_done(base::Task& t);
    static void write_work(base::Task& t);
    static void write_done(base::Task& t);

    base::Workers& workers_;
    bool sync_, writes_, sync_all_ = false, read_failed_ = false;
    u32 jobs_ = 0, failures_ = 0;
    u64 asked_ = 0;
    // Files with a write out. Cold: a join, a leave, an autosave.
    std::unordered_map<std::string, Entry> writing_;
    std::unordered_map<std::string, std::vector<u8>> failed_;  // ...that could not be written: what they were to hold
};

// ---- a file of the server's own that is read as the world opens, by the thread that opens it, before there is a game
// (scoreboard.bin, storages.bin). What it holds; false: there is no such file. One that is there and cannot be read has nothing.
// ...and one of more than `most` bytes likewise.
bool file_there(const std::string& path, std::vector<u8>& bytes, usize most = ~usize{0});
// One that is there and is none of ours - a later version's, one that names a block there is no more, a disk that fails - is
// somebody's all the same: it is moved aside, and nothing is written over it - but by a server that only reads its world
// (`writes`), which touches nothing. `then`: what that comes to, for the log.
void set_aside(const std::string& path, const char* then, bool writes);
// Where such a file goes: beside it, `<path>.unreadable`, or -2, -3... behind that - the first that was put there stays the
// first.
std::string unreadable_name(const std::string& path);

}  // namespace server
