// SPDX-License-Identifier: GPL-3.0-or-later
#include <fcntl.h>
#include <linux/futex.h>
#include <malloc.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>

#include "base/cgroup.hpp"
#include "base/clock.hpp"
#include "base/platform.hpp"

namespace base {

// ---------------------------------------------------------------------------- files

File open_file(const char* path, u32 mode) {
    int flags = O_CLOEXEC;
    flags |= (mode & kOpenWrite) ? ((mode & kOpenRead) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (mode & kOpenCreate) flags |= O_CREAT;
    if (mode & kOpenTruncate) flags |= O_TRUNC;
    return ::open(path, flags, mode & kOpenPrivate ? 0600 : 0644);
}

void close_file(File f) { ::close(f); }

bool pread_all(File f, u8* to, usize n, u64 at) {
    while (n) {
        const ssize_t got = ::pread(f, to, n, static_cast<off_t>(at));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        to += got, at += static_cast<u64>(got), n -= static_cast<usize>(got);
    }
    return true;
}

bool pwrite_all(File f, const u8* from, usize n, u64 at) {
    while (n) {
        const ssize_t put = ::pwrite(f, from, n, static_cast<off_t>(at));
        if (put < 0 && errno == EINTR) continue;
        if (put <= 0) {
            if (put == 0) errno = EIO;  // (a write that writes nothing says nothing either)
            return false;
        }
        from += put, at += static_cast<u64>(put), n -= static_cast<usize>(put);
    }
    return true;
}

i64 file_size(File f) {
    struct stat st{};
    return ::fstat(f, &st) == 0 ? static_cast<i64>(st.st_size) : -1;
}

bool sync_file(File f) { return ::fdatasync(f) == 0; }

bool lock_file(File f, bool shared) {
    struct flock fl{};
    fl.l_type = shared ? F_RDLCK : F_WRLCK;
    fl.l_whence = SEEK_SET;
    return ::fcntl(f, F_SETLK, &fl) == 0;
}

bool replace_file(const char* from, const char* to) { return std::rename(from, to) == 0; }
bool sync_folder(const char* path) {
    const int fd = ::open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0 || errno == EINVAL;  // (a file system that knows of no such thing)
    const int why = errno;
    ::close(fd);
    errno = why;
    return ok;
}

void remove_file(const char* path) { ::unlink(path); }

std::string file_error() { return std::strerror(errno); }
bool file_missing() { return errno == ENOENT; }

// ---------------------------------------------------------------------------- threads

void set_thread_name(const char* name) { pthread_setname_np(pthread_self(), name); }

void set_thread_background() {
    // (A thread has a niceness of its own on Linux: 0 is whoever calls. Five is a third of what the others weigh. It is a trade:
    // on a laptop whose eight threads were wanted by thirty, a view of ten in a new world was there in 3 s with none, in 4 with
    // five and in 5 to 8 with ten, and a tick took 13.5 ms meanwhile, 7.6 and 5.6.)
    setpriority(PRIO_PROCESS, 0, std::min(getpriority(PRIO_PROCESS, 0) + 5, 19));
}

namespace {
// One of the kernel's small files, whole; nothing where there is none.
std::string text_of(const std::string& path) {
    std::string out;
    const File f = open_file(path.c_str(), kOpenRead);
    if (f < 0) return out;
    char part[1024];
    for (;;) {
        const ssize_t got = ::read(f, part, sizeof part);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        out.append(part, static_cast<usize>(got));
    }
    close_file(f);
    return out;
}
}  // namespace

u32 usable_processors() {
    // (What std::thread::hardware_concurrency counts too. A set of the size there is a type for has room for 1024.)
    cpu_set_t may;
    u32 count = sched_getaffinity(0, sizeof may, &may) == 0 ? static_cast<u32>(CPU_COUNT(&may)) : 0;
    if (count == 0) count = static_cast<u32>(std::max(sysconf(_SC_NPROCESSORS_ONLN), 1L));
    // The group the process is in and every one around it: each may have a quota, and all of them hold. (In a container the
    // tree begins at the container's own group, whatever path the process is told: that one is looked at last.)
    std::string path(cgroup::path_of(text_of("/proc/self/cgroup")));
    for (;;) {
        if (const u32 share = cgroup::processors_of(text_of("/sys/fs/cgroup" + path + "/cpu.max")))
            count = std::min(count, share);
        if (path.empty()) return count;
        path.resize(path.rfind('/'));
    }
}

namespace {
long futex(std::atomic<u32>& word, int op, u32 value, const timespec* timeout) {
    static_assert(sizeof(std::atomic<u32>) == sizeof(u32));
    return syscall(SYS_futex, reinterpret_cast<u32*>(&word), op, value, timeout, nullptr, 0);
}
}  // namespace

u32 process_id() { return static_cast<u32>(::getpid()); }

void give_memory_back() {
#if defined(__GLIBC__)
    malloc_trim(0);
#endif
}

void wait_on(std::atomic<u32>& word, u32 expected, u64 timeout_ns) {
    const timespec timeout{static_cast<time_t>(timeout_ns / kNsPerSec), static_cast<long>(timeout_ns % kNsPerSec)};
    futex(word, FUTEX_WAIT_PRIVATE, expected, &timeout);
}

// (FUTEX_WAIT takes a time from now, FUTEX_WAIT_BITSET a moment of CLOCK_MONOTONIC. Whoever wakes one wakes the other.)
void wait_on_until(std::atomic<u32>& word, u32 expected, u64 at_ns) {
    const timespec at{static_cast<time_t>(at_ns / kNsPerSec), static_cast<long>(at_ns % kNsPerSec)};
    syscall(SYS_futex, reinterpret_cast<u32*>(&word), FUTEX_WAIT_BITSET_PRIVATE, expected, &at, nullptr, FUTEX_BITSET_MATCH_ANY);
}

void wake_one(std::atomic<u32>& word) { futex(word, FUTEX_WAKE_PRIVATE, 1, nullptr); }

void sleep_until_ns(u64 at_ns) {
    timespec ts{static_cast<time_t>(at_ns / kNsPerSec), static_cast<long>(at_ns % kNsPerSec)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
}

// ---------------------------------------------------------------------------- time

void local_time(std::time_t seconds, std::tm& out) { localtime_r(&seconds, &out); }

// ---------------------------------------------------------------------------- the console's input

Stdin::Stdin() : handle_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) { ok_ = handle_.load() >= 0; }

Stdin::~Stdin() {
    if (handle_.load() >= 0) ::close(static_cast<int>(handle_.load()));
}

isize Stdin::read(char* buf, usize n) {
    for (;;) {
        pollfd fds[2] = {{STDIN_FILENO, POLLIN, 0}, {static_cast<int>(handle_.load()), POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (fds[1].revents) return 0;
        const ssize_t got = ::read(STDIN_FILENO, buf, n);
        if (got < 0 && errno == EINTR) continue;
        return got;  // <= 0: end of input, or not ours to read (EIO: a background job)
    }
}

void Stdin::stop() {
    const u64 one = 1;
    if (::write(static_cast<int>(handle_.load()), &one, sizeof one) < 0) {}  // wakes the poll
}

// ---------------------------------------------------------------------------- stopping

namespace {
std::atomic<bool>* g_stop = nullptr;
void (*g_rung)(void*) = nullptr;
void* g_rung_ctx = nullptr;
void on_signal(int) {
    g_stop->store(true, std::memory_order_relaxed);
    if (g_rung) g_rung(g_rung_ctx);
}
}  // namespace

void on_stop_request(std::atomic<bool>& flag, void (*rung)(void*), void* ctx) {
    g_stop = &flag;
    g_rung = rung;
    g_rung_ctx = ctx;
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);
    // The console reads stdin. A background job that tries is stopped by the terminal unless
    // it says it does not mind: then the read fails and the server runs without a console.
    std::signal(SIGTTIN, SIG_IGN);
}

}  // namespace base
