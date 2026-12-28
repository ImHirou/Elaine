// SPDX-License-Identifier: GPL-3.0-or-later
// What the operating system is asked for, in one place: files, sleeping and waking, the console's
// input, the request to stop. (Aligned memory is base/aligned.hpp, which everything includes.)
//
// The server is built for Linux and measured there; Windows runs it (docs/conventions/platforms.md).
// Everything here is a call or two of the system behind a name that is the same on both -
// platform_linux.cpp, platform_win.cpp - and none of it is on a path that runs per packet or per
// entity. The network is not here: it is a backend of its own (net/reactor_uring.inl,
// net/reactor_iocp.inl).
//
// `_WIN32` and the system's headers are met in this file, base/aligned.hpp, the two implementations
// and the backends - nowhere else.
#pragma once

#include <atomic>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"

namespace base {

// ---- handles ---------------------------------------------------------------------------------
// A file and a socket as the system names them: a descriptor, or a HANDLE / SOCKET kept as the
// integer it is. Negative is "none" on both, so `fd < 0` reads the same everywhere.
#if defined(_WIN32)
using File = isize;
using Socket = isize;
#else
using File = int;
using Socket = int;
#endif
inline constexpr File kNoFile = -1;
inline constexpr Socket kNoSocket = -1;

// ---- files -----------------------------------------------------------------------------------
enum OpenMode : u32 {
    kOpenRead = 1,
    kOpenWrite = 2,
    kOpenCreate = 4,    // make it if it is not there
    kOpenTruncate = 8,  // empty it
    kOpenNew = 32,      // with kOpenCreate: it is made by this very call, or cannot be opened (file_taken)
    kOpenPrivate = 16,  // if it is made, nobody but its owner may read it (Windows: whoever may in its directory)
};
// kNoFile when it cannot be opened; file_error() and file_missing() then speak of this call.
File open_file(const char* path, u32 mode);
void close_file(File f);
// The whole range or false. Any number of threads may read one file while one writes it.
bool pread_all(File f, u8* to, usize n, u64 at);
bool pwrite_all(File f, const u8* from, usize n, u64 at);
i64 file_size(File f);   // -1: it cannot be told
bool sync_file(File f);  // what was written is on the disk (fdatasync)
// The whole file for this process alone, without waiting (vanilla's DirectoryLock: fcntl's lock
// there, LockFileEx here - FileChannel.tryLock on either system). The lock goes with the handle.
// `shared`: any number of processes may hold it so at once, and none for itself alone meanwhile.
bool lock_file(File f, bool shared = false);
// `from` takes the place of `to`, which may be there: a reader sees one or the other, whole.
bool replace_file(const char* from, const char* to);
// ...and which of them it is after the power has failed: what was done to a folder's names is on the disk. (Windows: nothing.)
bool sync_folder(const char* path);
void remove_file(const char* path);
// Of the call of this thread that failed last.
std::string file_error();
bool file_missing();
bool file_taken();  // ...kOpenNew: there is one of that name

// ---- the program's own pages -------------------------------------------------------------------
// Whether the program may write `bytes` from `at` on, whole pages of its own data: whoever does where it may not is stopped there
// and then. False: the system would not. (Windows: nothing is done, and nobody asks.)
inline constexpr usize kPage = 4096;
bool protect_pages(void* at, usize bytes, bool writable);

// ---- threads ---------------------------------------------------------------------------------
void set_thread_name(const char* name);  // of the calling thread; fifteen characters at most
// From here on the calling thread gives way: where there is not a processor for each, the threads that did not ask for this
// run first. For work that is long and nobody waits for by the tick.
void set_thread_background();
// How many processors this process may keep busy: those it is let run on, and no more than it has a share of - on Linux a
// container's or a service's quota (base/cgroup.hpp), a part of a processor as a whole one. At least one.
// (More threads at work than that, and what is left of the period all of them stand still, the one that ticks as well.)
u32 usable_processors();
u32 process_id();
// What this process has freed and its allocator keeps goes back to the system. Takes milliseconds: for a server that nobody is
// on.
void give_memory_back();
// What each thread of this process has had so far: how long it was on a processor, and how long it was ready to run and none was
// free. For a report (server/profile.hpp): it reads a file or two a thread. Nothing where the system does not say (Windows).
struct ThreadTime {
    u32 id = 0;
    std::string name;
    u64 ran_ns = 0, wanted_ns = 0;
};
std::vector<ThreadTime> thread_times();
// How long this thread has been on a processor, in nanoseconds: what a piece of work takes, whoever else is at work. (In steps of
// some milliseconds on Windows.)
u64 thread_time();
// The machine and this process on it, a line each, under the words of vanilla's SystemReport.
std::vector<std::pair<std::string, std::string>> system_report();
// Sleep until `word` is not `expected` any more and somebody says so, or `timeout_ns` have
// passed; may return early. (std::atomic's own wait has no time limit.)
void wait_on(std::atomic<u32>& word, u32 expected, u64 timeout_ns);
// ...or until base::now_ns() is `at_ns`; as punctual as sleep_until_ns.
void wait_on_until(std::atomic<u32>& word, u32 expected, u64 at_ns);
void wake_one(std::atomic<u32>& word);
// Sleep until base::now_ns() is `at_ns`.
void sleep_until_ns(u64 at_ns);

// ---- time ------------------------------------------------------------------------------------
void local_time(std::time_t seconds, std::tm& out);

// ---- the console's input ---------------------------------------------------------------------
// Standard input, read by a thread of its own that another thread can tell to stop.
class Stdin {
  public:
    Stdin();
    ~Stdin();
    Stdin(const Stdin&) = delete;
    Stdin& operator=(const Stdin&) = delete;

    bool ok() const { return ok_; }
    // Blocks. What was read, or <= 0: the input ended, cannot be read (a background job without
    // the terminal), or stop() was called. After that it is not called again.
    isize read(char* buf, usize n);
    void stop();  // any thread; the read that is waiting returns
    // Any thread: nothing has been typed that was not read yet, and whoever read something has come for more. (Windows: true,
    // whatever there is.)
    bool at_rest() const;

  private:
    bool ok_ = false;
    std::atomic<isize> handle_{-1};  // Linux: the eventfd that wakes the poll; Windows: the reading thread
    std::atomic<u32> state_{0};      // Windows: 1 = asked to stop, 2 = the reader is out; Linux: 1 = the reader has what it read
};

// ---- stopping --------------------------------------------------------------------------------
// From now on `flag` is set when the server is asked to stop: SIGINT and SIGTERM; on Windows
// Ctrl+C and the window's close button (not a logoff or a shutdown: platform_win.cpp says why),
// where it also makes the console the server's - UTF-8, no QuickEdit. Called once, before any
// thread is started. `rung`: called with `ctx` when the flag has been set, to wake whoever acts on
// it - from a signal handler on Linux, so it does what one may: atomics, a futex (base::Bell::ring).
void on_stop_request(std::atomic<bool>& flag, void (*rung)(void*) = nullptr, void* ctx = nullptr);

}  // namespace base
