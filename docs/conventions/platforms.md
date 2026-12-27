# Platforms

**Linux x86-64 is what the server is built for and measured on.** Windows 10 (1903 or newer) on x86-64 *runs* it: a
developer's machine, a small server. Nothing here claims speed on Windows, and nothing done for Windows may change
what Linux does or cost it time - a change that touches a Linux path says why it is the same code there, or comes
with numbers (`perf` skill).

State (2026-12-05): the server **runs** on Windows - the cross-compiled `elaine.exe` (MinGW-w64 GCC 16.2) was
started and played on by two people. **Not run on a Windows machine yet**: `install.ps1`, a native build in MSYS2,
the unit tests and scenarios, mcgen, the probes (their portable half runs on Linux, below). Say "not verified on
Windows" of those, and of whatever you add there, until somebody ran it.

## The seam

`_WIN32` and the system's headers stand in these files and nowhere else:

| File | What |
|---|---|
| `src/base/platform.hpp` | The interface: files (open, positional read and write, size, sync, lock, replace), `wait_on` / `wake_one`, `sleep_until_ns`, `set_thread_name`, `set_thread_background` (a thread that gives way to the others: a niceness, or a priority below normal), `usable_processors` (how many the process may keep busy; what Linux's files say of a quota is read by `base/cgroup.hpp`, which knows no system), `protect_pages` (of the program's own data: whether it may be written), `local_time`, `Stdin`, `on_stop_request`, the types `File` and `Socket` |
| `src/base/platform_linux.cpp`, `platform_win.cpp` | Its two implementations; CMake compiles one |
| `src/base/platform_sockets.hpp`, `platform_sockets_linux.cpp`, `platform_sockets_win.cpp` | Sockets for what is asked seldom - the remote console, the query (`remote-console.md`): open, accept, send, receive, sleep on several (`poll`, `WSAPoll`), the machine's own address. Not for players. The Windows half compiles (2026-12-26) and has not been run |
| `src/base/aligned.hpp` | `aligned_new` / `aligned_delete` / `aligned_realloc` (apart, because everything includes it) |
| `src/net/reactor_uring.inl`, `reactor_iocp.inl` | The reactor's backend, with `reactor_*_members.inl` (what it adds to the class) and three `#if`s in `reactor.hpp` |
| `src/server/login/session_auth_curl.cpp`, `session_auth_winhttp.cpp` | The session server's request, behind `server/login/session_http.hpp` |
| `tests/integration/plat.py`, `tools/vanilla/host.py` | The same seam for the Python tools |

Rules:

- **A call the system must answer goes through `base/platform.hpp`.** Add the function there, the Linux side as the
  call it was, the Windows side beside it. Not in the file that needs it, and no `#if` there.
- **What compiles on both is left alone**: `<pthread.h>` (winpthreads has it), `std::thread`, `clock_gettime`
  (`base/clock.hpp`), `std::filesystem`, the SIMD. A wrapper for something that needs none is one more thing to be wrong.
- **Aligned memory has a free of its own.** What `base::aligned_new` gave goes back through `base::aligned_delete`:
  on Windows `free()` does not take it. A pointer that may be either a `ByteBuf`'s storage or a block of its own (a
  chunk's frame) is an aligned one. `std::free` is for what `malloc` / `realloc` gave.
- **The reactor's backend is compiled into `reactor.cpp`** (`#include` at its end), not beside it: on the path of a
  packet nothing is a call into another file. What a backend must give the shared logic is in `reactor_iocp.inl`'s
  head: every operation that was started is reported once, also when it is cancelled.
- **The stack is aligned to 16 bytes on Win64, and GCC forgets it** (PR target/54412): a 32-byte value - a struct
  passed by value, a spilled `__m256i` - is moved to the stack with the aligned instruction, which is an access
  violation whenever the stack stands at 16 mod 32. A `base::Task` passed by value was thirteen such places.
  `CMakeLists.txt` has the assembler write every such move unaligned (`-Wa,-muse-unaligned-vector-move`, when
  compiling and at the link, where LTO makes the code), and `tools/cross/check_exe.py` looks into an executable for
  what got past it. Run it on a cross build before its executables are handed on. (The link-time cache does not
  notice a changed `-Wa` flag: remove `build/<preset>/lto-cache` after touching one.)
- **`long` is 32 bits on Windows.** Use `i64` / `u64`; a `long` belongs to an API that asks for one. The log's format
  is checked as `gnu_printf` (`%zu`, `%lld`).
- **A path is UTF-8** and is handed to the system as it is: `base::open_file` converts, and the manifest every
  executable carries (`src/base/windows.manifest`) makes UTF-8 the code page for `fopen`, `std::filesystem` and
  yyjson. Join with `/`.

## What Windows does differently

| | Linux | Windows |
|---|---|---|
| Network | io_uring: multishot accept and receive, provided buffers, a reactor a `net-thread`, each with its own listener (`SO_REUSEPORT`) | An I/O completion port: one `AcceptEx`, one `WSARecv` and one `WSASend` in flight per connection. **One reactor** (`Reactor::kMaxThreads`; `net-threads` is cut to it) |
| Stopping | SIGTERM / SIGINT; exit code 0 | Ctrl+C, or `stop` on the console; exit code 0. The window's close button too, within the five seconds the system gives. **Not** a logoff or a shutdown of the system: Windows does not tell a console process that loads user32, and OpenSSL does - a server that is to outlive them is stopped first. (Ending the process from outside saves nothing: `TerminateProcess` is no request) |
| The console | The terminal's | Made the server's when it starts: UTF-8 out (the code page is put back at exit), typed lines read as UTF-16, QuickEdit off (a click in the window would hold the tick thread at its next line of the log) |
| Session server | libcurl | WinHTTP (the system's certificates; no file of them to ship) |
| The binary | Shared libraries of the distribution | One `elaine.exe`, linked statically: copy it and run it |
| Sanitizers | `dev` preset: ASan / UBSan / LSan - the gate of AGENTS.md | None (MinGW-w64's GCC has none): `dev` is a debug build with `DCHECK`s. **The gate is Linux's** |
| Timers | The kernel's | 1 ms timer ticks for the process and a high-resolution timer for the tick's sleep (`platform_win.cpp`) |
| Processors | Those the process is let run on, and no more than its control group's quota (`cpu.max`, version 2) or that of a group around it | Those it is let run on; a job object's limit is not looked at |
| What a thread has had (`thread_times`, for `/perf`) | `/proc/self/task/*/schedstat` | Not asked: the report says so |
| The tables that a data pack may change (`base/live.hpp`) | In pages that nobody may write but who changes them | Ordinary data: a stray write there is not stopped |
| Workers that generate | A niceness of five: a third of what another thread weighs, but always something | A priority below normal: an order and no share - on a machine that is busy they wait for what is above them. What that does to a new world there is not verified |
| Toolchain | GCC 15+ or Clang | MinGW-w64's GCC only (MSYS2 UCRT64): the code is gnu++23, and MSVC has neither its attributes nor `#embed` |
| Dependencies | liburing, libdeflate, OpenSSL, libcurl, yyjson, GoogleTest | libdeflate, OpenSSL, yyjson, GoogleTest (MSYS2 packages, static) |

## Building for Windows

On Windows: `install.ps1` (MSYS2, a JDK, the packages, the tables, the build), then MSYS2's **UCRT64** shell for
everything else - `cmake --preset release`, `python tools/check.py`. The tools run under UCRT64's python, which is
a Windows python; MSYS2's own (`/usr/bin/python`) is refused.

From Linux, to see that the Windows side still compiles and links (what it makes is run on Windows, not here):

```sh
tools/cross/sysroot.py                                     # MSYS2's packages, by sha256, into .cache/cross/sysroot
cmake --preset windows-cross && cmake --build --preset windows-cross --target server_exe unit_tests
tools/cross/check_exe.py build/windows-cross/*.exe         # no aligned 32-byte moves in our code (above)
```

The compiler is the distribution's `x86_64-w64-mingw32-g++` (Arch: `mingw-w64-gcc`), or one unpacked under
`.cache/cross/toolchain/usr` (`cmake/mingw-w64.cmake` looks in both). Its link-time warnings are worth reading: it
found three stack arrays a wide store ran past, which GCC for Linux had not said.

On Windows itself, if GCC says it cannot write the precompiled header (it is some 160 MB, and a GCC hosted on
Windows has had a limit below that), configure with `-DMC_PCH=OFF`.

**A change to `src/` that touches the seam is cross-built before it is called done**, and its Windows half is said
to be unverified until somebody ran it there.

## The Python tools

`plat.py` has the two ways of each thing - asking a server to stop, a process's CPU time, whether a process lives,
a detached child - and `host.py` the console of a server where there are no FIFOs (a relay on a local socket).
On Linux each is the code the tools had before.

`MC_WINDOWS_WAYS=1` makes the tools go the Windows way on Linux wherever that way is plain Python - a server
stopped by `stop`, its start read in its log, consoles through the relay:

```sh
MC_WINDOWS_WAYS=1 python3 tests/integration/run.py build/release/elaine -j 0 -q
MC_WINDOWS_WAYS=1 python3 tools/vanilla/compare.py command_probe -k give
python3 tools/vanilla/host.py --selftest
```

Run these when you change `plat.py`, `host.py`, `Server.stop()` or how `compare.py` holds a server: it is the only
run the Windows branches get on this machine. What they cannot cover - the ctypes calls, `install.ps1`, a real
Windows python - is a Windows machine's to run (CI's `windows` job, once it is pushed).

The generated tables must come out **byte for byte** what their lock says on Windows too: mcgen runs python in
UTF-8 mode there and starts the JVM with UTF-8 output and an English locale (`JAVA_FLAGS`). A file a tool reads or
writes as text is UTF-8 with `\n`; say `newline="\n"` when the file is in git.
