// SPDX-License-Identifier: GPL-3.0-or-later
// Windows 10 (1903 and later). Not measured and not tuned: it is here so that the server runs.
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <pthread.h>
#include <timeapi.h>

#include <algorithm>
#include <cstdio>
#include <thread>

#include "base/clock.hpp"
#include "base/platform.hpp"

// MinGW-w64's startup code expands * and ? in the arguments unless told not to: --motd=* is a motd.
extern "C" {
int _dowildcard = 0;
}

namespace base {

namespace {

// Paths are UTF-8 here and UTF-16 there.
std::wstring wide(const char* s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? static_cast<usize>(n) : 1, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    w.resize(w.size() - 1);  // (the terminator was converted with the rest)
    return w;
}

HANDLE handle_of(File f) { return reinterpret_cast<HANDLE>(f); }

// What the file function that failed last on this thread said. Kept apart from GetLastError(),
// which whatever is called on the way out - a CloseHandle, a free - may change.
thread_local DWORD t_error = 0;
bool failed() {
    t_error = GetLastError();
    return false;
}

// Waits and sleeps are counted in the system's timer ticks, 15.6 ms unless a process asks for
// finer ones - and a tick of the game is 50 ms, of a test 10.
const struct FineTimer {
    FineTimer() { timeBeginPeriod(1); }
    ~FineTimer() { timeEndPeriod(1); }
} g_fine_timer;

}  // namespace

// ---------------------------------------------------------------------------- files

File open_file(const char* path, u32 mode) {
    DWORD access = 0;
    if (mode & kOpenRead) access |= GENERIC_READ;
    if (mode & kOpenWrite) access |= GENERIC_WRITE;
    const DWORD how = (mode & kOpenNew)        ? CREATE_NEW
                      : (mode & kOpenCreate)   ? ((mode & kOpenTruncate) ? CREATE_ALWAYS : OPEN_ALWAYS)
                      : (mode & kOpenTruncate) ? TRUNCATE_EXISTING
                                               : OPEN_EXISTING;
    // Shared in every way, as a file is on Linux: another handle may read it, write it, and
    // rename a new file over it (replace_file) while this one is open.
    const HANDLE h = CreateFileW(wide(path).c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        failed();
        return kNoFile;
    }
    return reinterpret_cast<File>(h);
}

void close_file(File f) { CloseHandle(handle_of(f)); }

// A handle that was not opened for overlapped I/O still takes a position with each call: that
// is pread and pwrite. The system serializes the calls on one handle; the file position they
// leave behind is nobody's.
bool pread_all(File f, u8* to, usize n, u64 at) {
    while (n) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(at);
        ov.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(handle_of(f), to, static_cast<DWORD>(std::min<usize>(n, 1u << 30)), &got, &ov)) return failed();
        if (got == 0) {
            t_error = ERROR_HANDLE_EOF;
            return false;
        }
        to += got, at += got, n -= got;
    }
    return true;
}

bool pwrite_all(File f, const u8* from, usize n, u64 at) {
    while (n) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(at);
        ov.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD put = 0;
        if (!WriteFile(handle_of(f), from, static_cast<DWORD>(std::min<usize>(n, 1u << 30)), &put, &ov)) return failed();
        if (put == 0) {
            t_error = ERROR_WRITE_FAULT;
            return false;
        }
        from += put, at += put, n -= put;
    }
    return true;
}

i64 file_size(File f) {
    LARGE_INTEGER size;
    if (!GetFileSizeEx(handle_of(f), &size)) {
        failed();
        return -1;
    }
    return size.QuadPart;
}

bool sync_file(File f) { return FlushFileBuffers(handle_of(f)) ? true : failed(); }

bool lock_file(File f, bool shared) {
    OVERLAPPED ov{};  // from byte 0, as FileChannel.tryLock() does
    const DWORD how = (shared ? 0 : LOCKFILE_EXCLUSIVE_LOCK) | LOCKFILE_FAIL_IMMEDIATELY;
    return LockFileEx(handle_of(f), how, 0, MAXDWORD, MAXDWORD, &ov) ? true : failed();
}

bool replace_file(const char* from, const char* to) {
    const std::wstring a = wide(from), b = wide(to);
    // Whoever has `to` open without sharing it for deletion - a virus scanner, an indexer, an
    // editor - holds this up for as long as it reads: a moment, as a rule.
    for (u32 attempt = 0;; ++attempt) {
        if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        const DWORD e = GetLastError();
        if ((e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) || attempt == 100) {
            t_error = e;
            return false;
        }
        Sleep(10);
    }
}

// (The journal of NTFS has the names in the order in which they were given; a folder has no handle that can be flushed without
// the rights of an administrator.)
bool sync_folder(const char*) { return true; }

void remove_file(const char* path) { DeleteFileW(wide(path).c_str()); }

std::string file_error() {
    char text[256];
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, t_error,
                             MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), text, sizeof text, nullptr);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == '.' || text[n - 1] == ' ')) --n;
    if (n == 0) return "error " + std::to_string(t_error);
    return std::string(text, n);
}

bool file_missing() { return t_error == ERROR_FILE_NOT_FOUND || t_error == ERROR_PATH_NOT_FOUND; }
bool file_taken() { return t_error == ERROR_FILE_EXISTS; }

bool protect_pages(void*, usize, bool) { return true; }

// ---------------------------------------------------------------------------- threads

// (winpthreads': SetThreadDescription where the system has it.)
void set_thread_name(const char* name) { pthread_setname_np(pthread_self(), name); }

// (A priority is an order here, where a niceness on Linux is a share: with no processor left over these threads do not run less,
// they wait. What a busy machine makes of that is not verified.)
void set_thread_background() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

// (A job object may hold a process to less, as a container's does: that is not looked at.)
u32 usable_processors() { return std::max(std::thread::hardware_concurrency(), 1u); }

u32 process_id() { return GetCurrentProcessId(); }

// (Not asked: which thread is whose is the C++ library's to know here, and nobody has measured on Windows.)
std::vector<ThreadTime> thread_times() { return {}; }
u64 thread_time() {
    FILETIME began, ended, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &began, &ended, &kernel, &user)) return 0;
    const auto of = [](const FILETIME& t) { return u64{t.dwHighDateTime} << 32 | t.dwLowDateTime; };
    return (of(kernel) + of(user)) * 100;
}
std::vector<std::pair<std::string, std::string>> system_report() {
    std::vector<std::pair<std::string, std::string>> out;
    out.emplace_back("Operating System", "Windows (amd64)");
    out.emplace_back("CPUs", std::to_string(usable_processors()));
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    if (GlobalMemoryStatusEx(&memory)) {
        out.emplace_back("Physical memory (MiB)", std::to_string(memory.ullTotalPhys >> 20));
        out.emplace_back("Physical memory available (MiB)", std::to_string(memory.ullAvailPhys >> 20));
    }
    return out;
}
void give_memory_back() {}  // (the process's heap gives back by itself what it gives back)

void wait_on(std::atomic<u32>& word, u32 expected, u64 timeout_ns) {
    static_assert(sizeof(std::atomic<u32>) == sizeof(u32));
    // Whole milliseconds, and never none: a wait of zero would be a loop that burns a core.
    const u64 ms = std::max<u64>(1, timeout_ns / 1'000'000);
    WaitOnAddress(&word, &expected, sizeof expected, static_cast<DWORD>(std::min<u64>(ms, 60'000)));
}

// A wait on an address ends by the millisecond, and a tick wants better: the last two are slept by the timer that has it
// (sleep_until_ns), deaf to a ring - which is found when they are over.
void wait_on_until(std::atomic<u32>& word, u32 expected, u64 at_ns) {
    const u64 now = now_ns();
    if (at_ns <= now) return;
    if (at_ns - now > 2 * kNsPerMs)
        wait_on(word, expected, at_ns - now - kNsPerMs);
    else if (word.load(std::memory_order_seq_cst) == expected)
        sleep_until_ns(at_ns);
}

void wake_one(std::atomic<u32>& word) { WakeByAddressSingle(&word); }

void sleep_until_ns(u64 at_ns) {
    // A timer of the thread's own that is good to a fraction of a millisecond (Windows 10 1803);
    // an ordinary one, good to the timer tick, where the system does not know the flag.
    thread_local const HANDLE timer = [] {
        HANDLE t =
            CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        return t ? t : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }();
    const u64 now = now_ns();
    if (at_ns <= now) return;
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>((at_ns - now) / 100);  // negative: from now, in 100 ns
    if (timer && due.QuadPart != 0 && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        WaitForSingleObject(timer, INFINITE);
    } else {
        Sleep(static_cast<DWORD>((at_ns - now) / 1'000'000));
    }
}

// ---------------------------------------------------------------------------- time

void local_time(std::time_t seconds, std::tm& out) { localtime_s(&out, &seconds); }

// ---------------------------------------------------------------------------- the console's input

Stdin::Stdin() { ok_ = true; }

Stdin::~Stdin() {
    const isize t = handle_.load();
    if (t >= 0) CloseHandle(reinterpret_cast<HANDLE>(t));
}

// A read of standard input cannot be waited for beside something else here (a pipe is not a
// thing to wait on, and a console is ready at every key and mouse event, a line or not). So the
// read blocks, and stop() takes it out of the system's hands.
isize Stdin::read(char* buf, usize n) {
    isize result = 0;
    if (state_.load() == 0) {
        if (handle_.load() < 0) {  // who is reading: stop() cancels this thread's read
            HANDLE me = nullptr;
            if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &me, 0, FALSE,
                                DUPLICATE_SAME_ACCESS))
                handle_.store(reinterpret_cast<isize>(me));
        }
        const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        DWORD got = 0, mode = 0;
        if (!in || in == INVALID_HANDLE_VALUE) {
            // (no standard input at all: a service)
        } else if (GetConsoleMode(in, &mode)) {
            // A console is read as UTF-16 and handed on as UTF-8: read as bytes it gives the
            // console's code page, and that is not UTF-8 whatever the process's is.
            wchar_t typed[1024];
            const DWORD most = static_cast<DWORD>(std::min<usize>(n / 3, 1024));  // (a unit is three bytes at most)
            if (ReadConsoleW(in, typed, most, &got, nullptr) && got)
                result =
                    WideCharToMultiByte(CP_UTF8, 0, typed, static_cast<int>(got), buf, static_cast<int>(n), nullptr, nullptr);
        } else if (ReadFile(in, buf, static_cast<DWORD>(n), &got, nullptr)) {
            result = static_cast<isize>(got);
        }
        if (state_.load() != 0) result = 0;
    }
    if (result <= 0) state_.store(2);
    return result;
}

bool Stdin::at_rest() const { return true; }

void Stdin::stop() {
    u32 running = 0;
    state_.compare_exchange_strong(running, 1);
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    // Until the reader says it is out: it may be on its way into the read, and a cancel that
    // comes before the read is lost.
    const ULONGLONG began = GetTickCount64();
    bool nudged = false;
    while (state_.load() != 2) {
        const ULONGLONG waited = GetTickCount64() - began;
        const isize t = handle_.load();
        if (t >= 0) {
            CancelSynchronousIo(reinterpret_cast<HANDLE>(t));
            if (waited >= 50 && !nudged) {
                nudged = true;
                // A console that does not give the read back: a line ends it. (An empty line is
                // not a command, and the reader drops what comes after it was told to stop.)
                INPUT_RECORD enter[2]{};
                for (u32 i = 0; i < 2; ++i) {
                    enter[i].EventType = KEY_EVENT;
                    enter[i].Event.KeyEvent.bKeyDown = i == 0;
                    enter[i].Event.KeyEvent.wRepeatCount = 1;
                    enter[i].Event.KeyEvent.wVirtualKeyCode = VK_RETURN;
                    enter[i].Event.KeyEvent.uChar.UnicodeChar = L'\r';
                }
                DWORD put = 0;
                WriteConsoleInputW(in, enter, 2, &put);
            }
        }
        if (waited >= 2000) {  // two seconds: the thread is not coming back, and the process is ending
            if (t >= 0) TerminateThread(reinterpret_cast<HANDLE>(t), 0);
            state_.store(2);
            return;
        }
        Sleep(1);
    }
}

// ---------------------------------------------------------------------------- stopping

namespace {
std::atomic<bool>* g_stop = nullptr;
void (*g_rung)(void*) = nullptr;
void* g_rung_ctx = nullptr;

BOOL WINAPI on_console_event(DWORD event) {
    g_stop->store(true, std::memory_order_relaxed);
    if (g_rung) g_rung(g_rung_ctx);
    // Ctrl+C and Ctrl+Break: handled, the server goes on to save and stop. A closed window: the
    // process is ended when this function returns, so it does not return - main() ends the
    // process when it is done, and the system gives it five seconds, which a large world may
    // not be saved in (what was saved before stays whole: world/region.hpp).
    // A logoff or a shutdown of the system does not come here at all: Windows tells that to
    // console processes only if they load neither user32 nor gdi32, and OpenSSL loads both. A
    // server that is to outlive them is stopped by `stop` first, or runs as a service.
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) return TRUE;
    Sleep(INFINITE);
    return TRUE;
}
}  // namespace

void on_stop_request(std::atomic<bool>& flag, void (*rung)(void*), void* ctx) {
    g_stop = &flag;
    g_rung = rung;
    g_rung_ctx = ctx;
    SetConsoleCtrlHandler(on_console_event, TRUE);
    // The log is UTF-8, and so is what the console shows of it from here on. (A console keeps its
    // code page when the process is gone: it is put back.)
    static const struct Console {
        UINT out = GetConsoleOutputCP();
        DWORD mode = 0;
        bool has_mode = false;
        Console() {
            if (out) SetConsoleOutputCP(CP_UTF8);
            // QuickEdit: a click in the window selects text and holds whoever writes to it - the
            // tick thread, at its next line of the log - until a key is pressed. Off.
            const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
            has_mode = in && in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode);
            if (has_mode) SetConsoleMode(in, (mode & ~static_cast<DWORD>(ENABLE_QUICK_EDIT_MODE)) | ENABLE_EXTENDED_FLAGS);
        }
        ~Console() {
            if (out) SetConsoleOutputCP(out);
            if (has_mode) SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), mode);
        }
    } console;
    // Lines of the log as they are written, whatever stderr is (a pipe is fully buffered here).
    std::setvbuf(stderr, nullptr, _IONBF, 0);
}

}  // namespace base
