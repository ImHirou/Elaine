# The runtime of plugins (proposed 2026-12-29; nothing of it is built)

What carries a plugin's module: the engine, how it is put into this server, and what that costs. This file decides:

- **The engine is Wasmtime**, reached by its C interface, and there by the *unchecked* calls. Nothing of ours is written in Rust.
- **It is a library that is opened when there is a plugin** (`dlopen`), and not before: a server without plugins has no byte of it.
- **A module is compiled once**, by a worker, and kept as machine code in a file that every later start - and every other server of the machine -
  maps. A start with plugins it knows compiles nothing.
- **An instance is one thread's** - a game's, or its plugin's own (part 4) -, **and its memory never moves.** The server reads and writes it behind
  one comparison, without a call.
- **What a module may import is what the server hands it**, a row of a table each. Of WASI there is what cannot wait, and on a plugin's own thread
  files and sleep. All of that is ours: the engine's own would bring a thread for each processor along.
- **What goes wrong in a module is a return value.** Nothing unwinds through a frame of ours, and there is no `longjmp`. An instance that has trapped
  is not entered again, and is given up even while frames of it lie on the stack.
- **One that does not return is ended** by the hub, which looks at every game four times a second as it is. No thread and no timer is added.
- **Modules lie eight deep in one another at the most** (part 2), and a game's thread has a stack of sixteen megabytes for it, which `main.cpp` asks
  for before it makes the thread.
- **WebAssembly 3.0 is on**, garbage collection and exceptions with it (Kotlin and Java need both). Threads, 64-bit and second memories are off, and
  so is the component model: from C it has only a slow way across.
- **Rust, C, C++, Zig, TinyGo, AssemblyScript, MoonBit and Kotlin run as they come.** Java does by way of TeaVM, and nobody promises it.

Every time given here was measured by somebody else on another machine, and it says by whom. None is ours: "What is to be measured". (Sizes are read
off the files.)

## The engines there are

As of 2026-12-29. *Speed*: how many times as long as native code libsodium's benchmarks take, built as plain WebAssembly [frank, June 2026]. *A call*:
what the way across costs a C++ program beside the call itself, read in the source of the version named.

| | Wasmtime | WAMR | Wasmer | WasmEdge | wasm2c (wabt) |
|---|---|---|---|---|---|
| Version | 52.0.1 (2026-12-22); long-term 48.0.12 (2026-12-17) | 2.4.6 (2026-11-17) | 7.6.0 (2026-12-04) | 0.19.0 (2026-12-18) | 1.0.42 (2026-09-15) |
| Makes code by | Cranelift, at run time or before | an interpreter, a small JIT, LLVM; ahead of time by a program of its own (`wamrc`, LLVM) | Cranelift, LLVM, a single-pass compiler | LLVM, or an interpreter | writing C, for a C compiler |
| Speed | 2.41 (46.0.0) | 1.57 (2.4.4) | 2.08 (7.1.0) | 1.74 (0.17.0) | "one of the best options", no number |
| A call | nothing on the heap, unchecked | nothing on the heap, where `wamrc` was told the signature | lists on the heap, either way | lists on the heap; six system calls to come in and go out | it is a C call |
| Garbage collection; today's exceptions | yes; yes | yes; **no** (the old ones, in the interpreter alone) | not looked at; yes | yes; yes (compiled since 0.18) | not looked at; yes |
| Ends a loop by | epochs, fuel | its thread manager, which has to be built in | metering; interrupts, "experimental" | cancelling, if compiled for it | nothing |
| The library is packaged by | Alpine, nixpkgs, Homebrew, MSYS2, the AUR | Alpine, nixpkgs, Homebrew | Arch, nixpkgs, Homebrew | Debian, Ubuntu, Fedora, openSUSE, Homebrew, the AUR | (a tool, everywhere) |
| Licence | Apache-2.0 with LLVM's exception | the same | MIT | Apache-2.0 | Apache-2.0 |

All these licences go with GPL-3.0-or-later.

**Why Wasmtime.** It is the only one that has all of these at once: a way across from C++ that puts nothing on the heap in either direction;
everything that Kotlin and Java ask for; a way to end a loop that costs a comparison; machine code that is kept in a file and mapped; two years of
support for every twelfth release, with every security fix; and binaries of its C library, made by the project itself, for Linux and for Windows. What
it is not is the fastest compiler of the table (with every feature that each of them has, it is just under 2 and Wasmer with LLVM 1.8 [frank,
December]), and it is not packaged where this server is built. But a plugin's time goes across the border and into the server, not into arithmetic: a
module that takes one and a half times as long to compute is felt less than a list on the heap with every call.

Why not the others:

- **WAMR** would be the better guest: C, built by our own compiler with our own flags, tens of kilobytes where only compiled modules are run. But it
  cannot run what Kotlin, TeaVM and C++ with exceptions produce: the exceptions they are written with are listed as not implemented, and the older
  kind works in its slow interpreter alone (`doc/stability_wasm_proposals.md`). Compiling is a second program that carries LLVM. And it had three
  releases in the last thirteen months, each to mend holes. If Kotlin and Java were given up for good, this is the one to look at again.
- **Wasmer**: its C library offers the standard `wasm.h` alone, in which every call turns its arguments into a list on the heap and back
  (`lib/c-api/src/wasm_c_api/externals/function.rs`). Arch packages it, with LLVM behind it.
- **WasmEdge**: a call of a host function makes lists for its arguments and its results (`CAPIHostFunc::run`, `lib/api/wasmedge.cpp`). Worse: each
  entry into compiled code installs handlers for `SIGSEGV`, `SIGBUS` and `SIGFPE`, and leaving takes them away again - to the system's default, not to
  whoever was there before (`Fault`, `lib/system/fault.cpp`; `Executor::enterFunction`). That is six system calls an event, AddressSanitizer without
  its handler behind the first, and a fault of another thread meanwhile led into undefined behaviour.
- **Translating to C** (wasm2c, w2c2): the cheapest call there can be. But whoever drops a plugin into a folder would need a compiler beside the
  server, which takes two seconds a module [frank, December], nothing ends a loop, and what is loaded in the end is a native library.
- **V8**: twice as fast as Wasmtime with Kotlin's code [amz], by the best collector there is. But no package on this system (`pacman -Si v8`), and -
  from memory, not checked again - a build system of its own, no interface that it promises to keep, and an isolate for each thread. It is a browser's
  engine, and the upkeep of one.
- **Interpreters** (wasmi 2.0.6, wasm3 0.9.1, WAMR's own): no executable memory, almost nothing to start - and four to fifteen times the instructions
  of Wasmtime's code (WAMR's fast one, over eighteen of nineteen programs [iso]). A tick has no room for that.
- **WARP** 5.0.0 (C++14, a single pass, small): WebAssembly 1.0 and sign extension. What Rust and clang write by default today does not load.
  **WAVM**: the fastest code of [frank] where no extension is used - and its last two nightly builds lie four years apart.
- **Isoline** (C++23, CMake, errors as `std::expected`, calls that keep their arguments in registers): on paper, this server's own engine. It is five
  weeks old, its first beta is of 2026-12-27, and its README says that it is not for production. A compiler of machine code is judged by years of
  others attacking it. (There is another such: clever-wasm, of this December too.) **To be looked at again in a year**: the engine is met in three
  files of ours ("Where it lives"), so another one is those three files.

## What a call costs

The C interface of Wasmtime, `(i32) -> i32` where not said otherwise, version 50.0.3, with epochs on.

| | ns | On | From |
|---|---|---|---|
| server → module, unchecked | 7.2 | Ryzen 9 9950X3D | [iso] `docs/design/typed-host-calls.md`, 2026-12-16 |
| | 16.0 | Apple M1 Max | [iso] pull request 394, 2026-12-17 |
| server → module, checked | 115 | M1 Max | the same |
| module → server, unchecked | 4.0 (75 to 83 instructions on x86-64) | M1 Max | [iso] `docs/performance.md`, 2026-12-19 |
| the same, looking the caller's memory up by its name | 50 (795 instructions) | M1 Max | the same, "context" |
| server → module → server, each inside the one before: one more of them | 21 as the first, 55 as the thirty-second | 9950X3D | [iso] issue 416, 2026-12-24 |
| what Rust's own typed calls took, where C's unchecked took 25 and 5 | 19 and 2 | not said; 2021 | Wasmtime pull request 3350 |

What follows:

- **Unchecked, always.** Checked is seven times as dear, and what it checks we know: the types of an import are compared once, when the instance is
  made.
- **The memory is never looked up in a call.** That is twelve times the call itself. An instance keeps where its memory is ("The memory of a module").
- **A shim in Rust would gain a nanosecond or two**, and cost everybody who builds the server a second toolchain. Since 2024 Rust's typed calls go by
  the same array of raw values as the C functions (Wasmtime pull request 8629: "There's no known faster way to invoke WebAssembly from the host"). So
  there is none.
- **To plan with, part 2 has 6 ns a call and 35 a delivery**, its own checks and copies counted in. (For the crossings alone, on a machine slower than
  those above, this file would take 8 and 20; nothing hangs on which of them is right.) Five hundred players who each move once a tick, a delivery
  each and five calls in it: 33 µs, of a tick's fifty thousand. A hundred thousand calls a tick are more than half a millisecond: what is asked of
  each entity or each block is asked of all of them at once.
- **Copying is not the cost.** Position and motion of five hundred players are 24 KB, about a microsecond; of twenty thousand entities a megabyte,
  some fifty.

## Where the library comes from

**No package of the systems that `install.sh` knows has it.** Arch's `wasmtime` (52.0.0) is the command line tool and nothing else; Debian, Ubuntu and
Fedora have none; the AUR's `libwasmtime` is the project's own archive, two versions behind. (The packages' file lists and Repology, 2026-12-29.
Alpine, nixpkgs, Homebrew and MSYS2 do have it.) The house rule - a dependency is a system package that CMake finds - cannot be kept with this engine.
**Question 1.**

Proposed: **the project's own binary, pinned.** Wasmtime publishes an archive of its C library with every release
(`wasmtime-v<version>-x86_64-linux-c-api.tar.xz`, 15 MB; for Windows `...-x86_64-windows-c-api.zip`).

- `tools/wasm/engine.py` fetches it, holds it against a SHA-256 that is in git (`tools/wasm/engine.lock`: the version, a line for each archive), and
  unpacks headers and library into `.cache/engine/<version>/`. `tools/cross/sysroot.py` does the like with MSYS2's packages. `install.sh` calls it.
- CMake takes the headers from there and puts the library beside the server, **with the version in its name**: `libwasmtime-52.0.1.so`. The file has
  no `SONAME` and the library no function that says which version it is, and a release may change the interface: the name is what keeps another one
  from being taken for it.
- `-DMC_WASM_ENGINE=system` takes a package's instead. Then the server asks as it opens it: it has the library compile a module of eight bytes, and
  what comes out says the version (its section `.wasmtime.engine`). Another than the headers': no plugins, and the log says why.
- Building it from source is the third way: Rust 1.98 for version 52, for everybody who builds the server. Not proposed.

What it needs: glibc 2.28, libgcc. What it is (48.0.12, by `size`): 24.7 MB of code and constants, 0.44 MB of data.

**Which release.** One comes each month and is supported for two; every twelfth is supported for two years - 48 until August 2028, the next is 60, in
August 2027. Each one that is supported gets every security fix (Wasmtime's `docs/stability-release.md`). Of the functions this design uses, sixteen
months (36 to 52) changed a `const` here and there.

One thing decides it: **up to version 51 the C library was built with the wrong garbage collector, "by accident"** (Wasmtime pull request 15499,
2026-12-01). It counts references, and what refers to itself in a circle is never freed. From 52 on it has the one that it should. So a Kotlin plugin
leaks on 48; nothing that manages its own memory minds - Rust, C, C++, Zig, TinyGo, AssemblyScript. Proposed: **52 now, moved month by month until 60,
and the long-term release from then on.** Question 2.

## Where it lives

A layer of its own, `wasm`, that knows nothing of the game; what it runs for is `server`'s.

| File | What |
|---|---|
| `src/wasm/library.hpp`, `library.cpp` | The engine's functions that are used, as a table of pointers (`wasm::api`), and opening it |
| `src/wasm/engine.hpp`, `engine.cpp` | `Engine`: the settings below. `Module`: compiled, whole, never changed again, any thread's to read. The files of compiled code |
| `src/wasm/instance.hpp`, `instance.cpp` | `Instance`: a module made live for one thread. `range`, `deliver`, `HostRow`, `host<>`, `Watch`: what the border (part 2) is written with |
| `src/wasm/system_calls.cpp` | What of WASI there is, for a game's instance and for a plugin's own thread: rows like any other |
| `src/base/platform.hpp` | Gains `open_library`, `library_symbol`, `program_folder`; `stack_for_threads`, `stack_here`, `stack_end`; `open_beneath` |

- `<wasmtime.h>` is included by `library.hpp`, and that by the three .cpp files of this layer. Nobody else sees a type of the engine's.
- **It is opened, not linked.** `wasm::open()` is called in `main.cpp`, if there is a plugin, before there is a second thread; the table is written
  there and never again (`tools/ci/checks.sh` lists it with what is "set once before any thread"). A call through it is what a call into a shared
  library is anyway, one jump through memory. If it were linked, the loader would give every server half a megabyte of the library's data and
  twenty-seven thousand relocations at each start, and whoever has no plugin would need the file.
- **A test puts functions of its own into that table**, and an `Instance` runs without a library: with a memory that is a `std::vector<u8>` and a
  `plugin_call` that is C++. That is how part 2's first step and its *restless* module need no engine.
- **Who owns what** - three rows for the table in `dimensions.md`:

| What | Whose | The others |
|---|---|---|
| The engine, and the modules as they were compiled | the hub, which has them compiled; made before the games, and what comes later is mailed whole | every game holds what its instances were made of (`std::shared_ptr<const wasm::Module>`), as it holds the packs' library |
| An instance: its memory, everything it was told | its thread's: a game's, or a plugin's own | never see it |
| Whether a thread is in a module, for how long, and whether that is to end (`wasm::Watch`) | that thread counts; the hub says what is late | - |

- The engine has locks of its own - for types, for the list of what code there is - and takes them when a module or an instance is made or goes. A
  call takes none (read: `invoke_wasm_and_catch_traps`, `HostFunc::array_call_trampoline`). What the modules of all games read together is one
  counter, the epoch.
- It has no thread: `parallel_compilation` is off, its own cache is not used, nor is its WASI.
- The functions: `wasm_config_new` and the setters below, `wasm_engine_new_with_config`, `wasm_engine_delete`, `wasmtime_engine_increment_epoch`;
  `wasmtime_module_new`, `_serialize`, `_deserialize_file`, `_imports`, `_exports`, `_delete`; `wasmtime_store_new`, `_context`, `_limiter`,
  `_epoch_deadline_callback`, `_delete`; `wasmtime_context_set_epoch_deadline`, `_take_exception`; `wasmtime_func_new_unchecked`,
  `wasmtime_func_call_unchecked`; `wasmtime_instance_new`, `wasmtime_instance_export_get`, `wasmtime_caller_export_get`; `wasmtime_memory_data`,
  `_data_size`; and what errors, traps, types and names are made, read and freed with. Some sixty.

### The settings

`wasm_config_new`, then `wasmtime_config_<name>_set`:

| Setting | Value | Why |
|---|---|---|
| `strategy`, `cranelift_opt_level` | Cranelift, speed | The other compiler, Winch, knows no epochs, and the worst holes of this year were its (43.0.1, 52.0.1) |
| `epoch_interruption` | on | "One that does not return" |
| `consume_fuel` | off | It counts every instruction: up to two or three times slower than epochs (the documentation of the latter) |
| `memory_reservation`, `memory_guard_size` | 4 GiB, 32 MiB (the defaults) | No access of a module is checked: what lies outside is pages that nobody has. Checked, code is 1.2 to 1.8 times as slow (Wasmtime's `docs/examples-fast-execution.md`) |
| `memory_may_move` | off | What is reserved is all that a memory can become: its place never changes, for us and for the compiled code |
| `max_wasm_stack` | 1 MiB | "The stack" |
| `signals_based_traps` | on | The pages that nobody has need it |
| `parallel_compilation` | off | A worker compiles; no pool of the engine's |
| `native_unwind_info` | off (on in a build for `perf`) | Nothing of ours unwinds |
| `target`, `cranelift_flag_enable` | the system's own triple; `has_avx2`, `has_bmi1`, `has_bmi2`, `has_fma`, `has_lzcnt`, `has_popcnt` and what lies below them | The server's own baseline and no more: what one machine compiled runs on every machine that runs the server |
| `concurrency_support`, `wasm_component_model` | off | "Which features are on", with the rest of `wasm_*` |
| the pooling allocator | not used | It is for thousands of instances that come and go. Ours are few and stay |

And one word of the environment, put there ahead of the engine, for the C interface has no setter for it: `WASMTIME_BACKTRACE_DETAILS=1`. With it a
module's line tables are kept beside its code, and are read when it traps; one that has none is none the worse.

## A call, both ways

```cpp
// src/wasm/instance.hpp. Three names of the engine's, which nobody looks into.
struct wasm_trap_t;
struct wasmtime_caller;
union wasmtime_val_raw;

namespace wasm {

// An argument or a result as compiled code hands it over: sixteen bytes. (wasmtime_val_raw_t; instance.cpp holds the two together
// with static_asserts.)
union RawValue { ::i32 i32; ::u32 u32; ::i64 i64; ::f32 f32; ::f64 f64; u8 v128[16]; };

// What compiled code calls. `me` is what the engine was given with the function: the instance that calls.
using HostFn = wasm_trap_t* (*)(void* me, wasmtime_caller*, wasmtime_val_raw* io, usize n);

// `kFn` is `void f(In& in, RawValue* io)`: its arguments from io[0] on, its result in io[0]. In is the server's own instance, which
// has this layer's as its base: the game, the inbox and the counts stand there (part 2).
template <auto kFn>
wasm_trap_t* host(void* me, wasmtime_caller*, wasmtime_val_raw* io, usize) {
    auto& in = static_cast<InstanceOf<kFn>&>(*static_cast<Instance*>(me));
    kFn(in, reinterpret_cast<RawValue*>(io));
    return LIKELY(!in.over()) ? nullptr : in.end_call();  // ("What goes wrong in a module")
}

// A function that a module may import. The rows are made from the interface's table (part 2).
struct HostRow {
    std::string_view area, name;  // (import "block" "set" ...)
    std::string_view type;        // "iiiii:i": the arguments, a colon, the result - i an i32, l an i64, f an f32, d an f64
    HostFn fn;                    // host<&t_block_set>
    u8 where;                     // in a game's instance, on a plugin's own thread: a bit each
};
```

- **An instance is made without a linker.** The module's imports are walked once (`wasmtime_module_imports`), each is looked for among the rows by its
  two names, held against the row's type, and made for this instance (`wasmtime_func_new_unchecked(context, type, row.fn, this, ...)`); all of them go
  to `wasmtime_instance_new` in their order. So a function of ours is told whose call it is in a register, and asks neither the engine nor a
  `thread_local`. (A linker's functions belong to no instance: each call would ask the engine twice.)
- `kFn` is a constant, so it is compiled into `host<kFn>`: between the module's code and the function stands the engine's trampoline, and nothing of
  ours.
- **A function of ours ends the module by `in.trap("words")`**, which marks the instance, and by returning. The engine takes a trap from the function
  that it called and from nobody else, so `host<>` hands it over, for all of them in one place: no function, and no trampoline that `gen.py` writes,
  asks for itself whether the instance is over.

**One door.** `_initialize`, where there is one, and `plugin_start` are called once, `plugin_call` from then on (part 2; `plugin_main` is a plugin's own
thread's). They are looked for by their names as the instance is made, and never again.

```cpp
// False: it did not come to its end - or was not entered at all, and then nothing has happened to it.
bool Instance::enter(const wasmtime_func& f, RawValue* io, u32 n) {
    if (UNLIKELY(base::stack_here() < least_)) return refuse(Failure::kNoStack);  // ("The stack")
    const Inside inside(*this);                                                   // ("One that does not return")
    wasm_trap_t* trap = nullptr;
    wasmtime_error_t* const error = api.func_call_unchecked(context_, &f, raw(io), n, &trap);
    return LIKELY(!error && !trap) || failed(error, trap);
}

// What it is told lies in its inbox already. `said`: what its handler answered.
bool Instance::deliver(i32 handler, i32 at, i32& said) {
    RawValue io[2] = {{.i32 = handler}, {.i32 = at}};
    const bool came = enter(door_, io, 2);
    said = came ? io[0].i32 : 0;
    return came;
}
```

`n` is the larger of the number of its arguments and that of its results. A module that was called may call the server, and that may call it again, or
another: the engine allows it and keeps its own books (`EntryStoreContext`). **An instance is not let go of while it is being called**: who unloads
one waits for a place in the loop where no module is under way.

**A module may run while its instance is being made** (Kotlin's does: its code has a start of its own). So `Inside` stands around the making as well,
and a function of ours that wants the memory then asks the caller for it (`wasmtime_caller_export_get`): the instance does not know it yet.

### The memory of a module

One memory, exported as `memory` (what every toolchain calls it). A module without one has no place for what it is told, and does not load. The server
has `base_` and `length_` of it.

```cpp
// `n` bytes of the module's memory from `at` on. Null: they are not all in it.
u8* range(u32 at, u32 n) {
    const u64 end = u64{at} + n;
    if (LIKELY(end <= length_)) return base_ + at;
    return end <= (length_ = api.memory_data_size(context_, &memory_)) ? base_ + at : nullptr;
}
```

- **It never moves** (the settings), so a pointer from `range` is good for as long as the instance is. What lies there is the module's to change
  whenever it runs: what is needed is read, and then something is called.
- **It only grows.** So a length that was true once is true still, and the engine is asked only about what lies beyond it. Nobody has to say that it
  grew.
- **The server never makes it larger, and writes only where it was lent room** (part 2's inbox). Go counts for itself where its memory ends
  (`runtime/mem_wasm.go`), and to Kotlin's allocator every address from 8 on is its own (`MemoryAllocation.kt`): both would give pages of the server's
  out to somebody else.
- It is reserved whole, and there page by page as it is written. What the module's file brings is mapped from that file, and copied as it is changed.
- How large it may become (part 4's number) is said once (`wasmtime_store_limiter`: bytes of a memory, entries of a table). A `memory.grow` past that
  answers -1, as every language's allocator expects. **The collector's heap is held to the same number, by itself**: a plugin in Kotlin may come to
  twice as much as one in Rust.

### The stack

A module runs on the stack of the thread that enters it. The engine lets an instance use 1 MiB (`max_wasm_stack`; its own default is half of that),
counted from where it was first entered, with what the server used in between: "max-wasm-stack is not stack-for-each-activation, and that's
intentional" (`EntryStoreContext::enter_wasm`). Behind that its call ends. Another instance that is entered from there has a megabyte of its own.

**Eight deep, then, are eight megabytes of modules at the most, and what the server puts between them.** For that half a megabyte each is reckoned:
the largest plain arrays on a game's stack that a search finds are of 16 KiB (`server/items/maps.cpp`) and 8 (a section's states), and how deep it
goes in fact is to be measured. Eight and four, and four more for the loop beneath and the last call above: **sixteen megabytes**.

**Where a game's thread gets them.** Today it has what nobody chose: `main.cpp` makes it as a `std::thread`, which has no word for a size, and so it
gets what the process was started with - eight megabytes where `ulimit -s` says so, two where that says "unlimited" (pthread_create(3)). On Windows it
is what the linker wrote into the program (`-Wl,--stack,8388608`). But it is the server that makes these threads, so it can ask:

- `main.cpp` calls `base::stack_for_threads(16 MiB)`, if there is a plugin, ahead of the workers. It is `pthread_setattr_default_np` (glibc 2.18),
  what every thread gets that is made without a word of its own: no other line changes, and a plugin's own thread has as much. On Windows the number
  for the linker becomes 16777216.
- It is address space and no memory: of a stack those pages are there that were once used. A build with AddressSanitizer, whose frames are larger,
  asks for twice as much.

**`enter` looks all the same**, by one comparison: whether 1.5 MiB of the thread's stack are left; and of an instance that is entered again in the
middle of its own call (part 2: `nested`), whether a quarter of its first megabyte is, for a trap there would end it. If not, it is not entered, and
nothing has happened to it: for who asks, that is *too deep* by another way. Where a thread's stack ends is asked once (`pthread_getattr_np`).

## What goes wrong in a module

| What | How it comes back |
|---|---|
| `unreachable` (a panic, an assertion), an address outside, a division by nought, a wrong entry of a table, the stack used up | a trap: `wasm_trap_t*`, with a code (`wasmtime_trap_code`) |
| A function of ours ended it (`in.trap("words")`) | the trap that `end_call` made of those words |
| An exception that the module threw and nobody caught (C++, Kotlin, Java) | a trap; the exception waits in the store, and is taken out (`wasmtime_context_take_exception`) |
| It ran for too long | an error of our own making (below) |
| It cannot be made: an import of nobody's or of another type, too much memory, no room | an error, with the engine's words |

- **Nothing unwinds through our frames.** The engine goes from the place of the trap back to where the module was entered, over its own frames alone,
  and that returns to us as any function does. (Since version 38 without `setjmp`: Wasmtime pull request 11592.) A function of ours has returned
  before anything happens. So `-fno-exceptions -fno-rtti` stay as they are.
- What is said of it: the module's functions by name, the innermost first, if it has a section of names; file and line, if it has line tables.
- **It is not entered again** (parts 2 and 4): its memory is as it was at that moment, half a change made. Another is made of the same module, and
  remembers nothing. (What that takes is number 4 of "What is to be measured", and the plugin's own start.)
- **It can be given up while frames of it lie on the stack.** An instance that was entered again in the middle of its own call may trap in the inner
  one, with the outer still beneath. The inner one returns to us; the instance is marked, and what it had in the server goes there and then. As
  control comes back to the outer one it ends where it had called us: `host<>` asks `over()` as the function returns, so no code of the module runs in
  between. The engine has nothing against it: each entry catches its own trap, and only a store that has components is closed by one
  (`StoreOpaque::set_trapped`, read in 52.0.1). When the outermost entry has returned, the store is let go of, and another instance may stand there.
- What it had asked the server to do is done. Nothing is taken back.

**Whose signal it is.** The engine takes `SIGSEGV`, `SIGILL` and `SIGFPE` for the whole process as it is made, and keeps whoever had them. Its handler
asks whether this thread is in a module, and at an instruction that is known to fault; if not, it calls the one before (Wasmtime's
`sys/unix/signals.rs`). So:

- **AddressSanitizer** was there first, and gets every fault of the server's own with its place and stack - and so do UBSan's traps, which are
  `SIGILL` (`src/base/sanitizers.cpp`). It sees nothing of what compiled code does, and takes every address in a module's memory for a good one.
- A thread that enters a module is given a stack for signals. Until version 48 it was let go in a way that made AddressSanitizer let go of it again,
  and with it of whatever had come to lie there: two months of random failures in somebody else's test runs (Wasmtime issue 13857). **Not below 48 in
  the `dev` build.**
- **LeakSanitizer** looks at the end: instances go with their games, modules and engine behind them. The library itself is not closed.
- The reactors, the workers and the hub never enter a module, and a fault is told to the thread that made it: their rings and their sleep see nothing
  of any of this. Nobody touches `SIGTERM`.
- If the two do not live together after all, the `dev` build can do without signals (`signals_based_traps` off: the same results, by comparisons). It
  would then test other code than is shipped: the second choice.
- A service for which systemd forbids executable memory (`MemoryDenyWriteExecute=yes`) can load no plugin. The log says so.

## One that does not return

Compiled code compares two numbers at the start of each function and at each turn of a loop: the engine's epoch, and the epoch until which this
instance may run. When the first has reached the second it calls a function of ours, which says "go on" or ends the call. The comparison costs 10 % of
a module's own time by the documentation, 14 % by a measurement of April 2026 (SpiderMonkey as the module; Wasmtime pull request 12990, whose author
would make 3 % of it by a page that is taken away: not finished, and not for calls like ours yet).

**The epoch moves only when somebody is late**, so nothing ticks for it. Each thread that enters modules has four words, in a line of cache of its
own:

```cpp
struct CACHE_ALIGNED Watch {
    std::atomic<u32> count{0};  // by that thread: one up as it goes into a module from outside of all, one up as it comes out. Odd is inside
    std::atomic<u32> late{0};   // by whoever watches it: the count that is to end
    std::atomic<u64> most{0};   // by that thread: how long this call may take. ns
    std::atomic<u64> ours{0};   // ...and what it has spent in functions of the server's that take long, since ever. ns
};
```

`Inside` writes the first and the third: three stores for an entry from outside of all, and no look at the clock. The hub reads them where it reads
the count of loops (`Hub::watch_loops`). It is up every 250 ms at the latest while anything ticks (`Hub::run`), also as a game is made and as it
stops; and on a server that sleeps because nobody is on (`Hub::sleeps`) no game is in the middle of a loop.

```cpp
// When it wants to look again: as the first of them would be late. (Not called where there is no plugin.)
u64 Hub::watch_modules(u64 now) {
    u64 next = now + 250 * base::kNsPerMs;
    for (const u32 game : games_) {
        wasm::Watch& w = plugins_->watch(game);
        const u32 count = w.count.load(std::memory_order_relaxed);
        const u64 ours = w.ours.load(std::memory_order_relaxed);
        Seen& seen = seen_[game];
        if (count != seen.count) seen = {count, now, ours};
        if ((count & 1) == 0) continue;
        const u64 most = w.most.load(std::memory_order_relaxed);
        const u64 late_at = seen.since + most + std::min(ours - seen.ours, 9 * most);
        if (now < late_at) {
            next = std::min(next, late_at);
        } else {
            w.late.store(count, std::memory_order_relaxed);
            engine_->next_epoch();
        }
    }
    return next;
}
```

- Every instance that runs then, on any thread, calls our function at its next turn. It holds its thread's count against `late`: the same - the call
  ends (`wasmtime_error_new`); another - "one epoch more", and it goes on. One that was not running is asked once, the next time it does. (The hub
  says who is late first and moves the epoch behind it; if a thread saw them the other way about, the hub's next look would end it.)
- **So a loop is ended between the limit and a quarter of a second behind it**, and the tick goes on. The quarter is how late the hub may have seen
  that the call had begun; from then on it sleeps no longer than until it would be late.
- **The limits are part 4's**: a second for a call (`plugins.call_ms`), ten for a start, or what a plugin's own file says. They are written into
  `most` with each entry.
- **What is ended is the innermost**, for that is what runs. It moves the count on by two as it goes, so the plugin around it begins anew, and is not
  ended for what it waited for.
- **The server's own time is not the module's.** A function that may take a millisecond or more - the table marks it (part 2): `block.fill` with its
  fifty, a line that waits for another dimension - looks at the clock twice and adds what it took to `ours`; of those that lie in one another, the
  outermost alone. So thirty fills in one handler, a second and a half of the server's, end nobody. **But all of a call together never takes longer
  than ten times the limit** (proposed to part 4, whose number it is), or a loop around a fill would have no end. What is shorter counts as the
  module's: a look at the clock is dearer than the call.
- **This ends the module's code, not ours.** A function of the server that takes long is not interrupted: each that takes a count or a box bounds it
  (`docs/for-opus.md`, section 2). Nor is one `memory.copy` of all that a module has, nor a collection: how long those take is bounded by how large
  its memory may be.
- An instance has its epoch before it is made (`wasmtime_context_set_epoch_deadline`): a module may begin to run as it is instantiated, and Kotlin's
  do.
- **Compiling cannot be ended.** That it takes as long as a hostile module likes is no fault to the engine's authors (their
  `docs/security-what-is-considered-a-security-vulnerability.md`). It is a worker's time and nobody's tick; the log says what is being compiled.

## What a module may import

**The interface's functions**, each by its area and its name (part 2). What is looked for and not found is not the end of the plugin:

| An import | What it is bound to |
|---|---|
| of one of our areas, with no row: the server is older than the plugin | `absent` (below). The module loads; a call of it ends the instance with words, and `server.has` says beforehand whether to come near it (part 2, "Versions") |
| with a row that is not good here: a block, on a plugin's own thread; a socket, in a game | `absent` as well |
| with a row, and another type than the row's | nothing: it was built from other rows, and does not load |
| of WASI's preview 1 | ours, below |
| `env.abort`, `env.trace`, `env.seed`: AssemblyScript's own | the log, and the instance ends; the log; a random number |
| of anybody else, or no function at all | nothing: it does not load, and the log says the name |

`absent` is one function for all of them, whatever they take and return: the engine makes a function of any type out of any `HostFn` - it is given the
type that the import itself says -, and this one looks at no argument and writes no result. What it was given beside it says who was called, by what
name, and why it is not there.

**WASI's preview 1.** Go, TinyGo, Kotlin and wasi-libc, with everything built on it, import some of it, for the time, for random numbers, to print a
panic; without it such a module does not load at all.

| Of `wasi_snapshot_preview1` | In a game's instance | On a plugin's own thread |
|---|---|---|
| `clock_time_get`, `clock_res_get` | The time of day, and a clock that only goes forward | the same |
| `random_get` | Random bytes, 64 KiB at the most in one call | the same |
| `fd_write` to 1 and 2 | The server's log, a line at a time, under the plugin's name | the same |
| `fd_read` from 0 | The end of the input | the same |
| `args_*`, `environ_*` | None | none |
| `fd_fdstat_get` of 0 to 2 | "A terminal" | the same |
| `fd_prestat_get`, `fd_prestat_dir_name` | `badf`: there are no folders, and so a language's library knows that there are no files | the folders that part 4 gives it |
| files: `path_open`, `fd_read`, `fd_write`, `fd_pread`, `fd_pwrite`, `fd_seek`, `fd_sync`, `fd_readdir`, `path_rename` and a dozen more | `nosys` | done, below those folders |
| `poll_oneoff`: sleeping | **The call ends here**: "a plugin may not sleep on a game's thread: ask for a timer". An answer at once would be a loop that burns the tick. (Sleeping for no time at all is answered) | it sleeps, on the thread's bell |
| `sched_yield` | Nothing | the same |
| `proc_exit` | The call ends here, and the log says that the plugin ended itself | the same |
| the rest: links, the times of files, sockets | `nosys` | `nosys` |

- Preview 2 and 3 are for components, of which there are none.
- A module that exports `_initialize` has it called once, before anything else (constructors of C++, Go's runtime). One with `_start` instead is a
  program and not a library: it does not load, and the log says how to build the other.

**Why the engine's own is used in neither place.** For one instance it could be: `wasmtime_linker_define_wasi`, and each function out of that linker.
But

- *it stands on a runtime of its own.* Everything of it that touches a file or sleeps goes through tokio, which is made as the first of these is
  called, with a thread for each processor (`crates/wasi/src/runtime.rs` and `p1.rs` of 52.0.1; the default is tokio's). On a machine with 64 of them
  forty servers of two dozen players would have 2560 threads more;
- *nobody can wake it.* An epoch ends what was compiled, and not what the engine's own functions wait for: a plugin that sleeps for an hour would be
  an hour at the stop;
- *its walls are where the holes were.* Three advisories since August say "filesystem sandbox escape": a slash at the end of a path, a link that is
  renamed, a drive's letter on Windows.

Ours leaves that wall to the kernel: `base::open_beneath` is `openat2` with `RESOLVE_BENEATH` and `RESOLVE_NO_MAGICLINKS`, which fails wherever a step
of the path leads out of the folder (Linux 5.6; this server asks for 6.0). What is no opening - to rename, to remove, to make a folder - opens the
parent folder so, and names the last piece in it. Windows has nothing like it: there a path would be opened a piece at a time, and a link refused.

## A thread that is no game's

Part 4 gives a plugin **a thread of its own**, with an instance that belongs to no game (the user is still to say yes). Of the engine that asks
nothing new: a compiled module is any thread's to make an instance of, an instance is one thread's at a time, and this one is made, entered and let go
of by that thread alone. It has a store of its own, the same bound on its memory, and the same one door: an ask that can wait - `login` - could be
heard there too, if part 4 wants it. What is different there:

- **What it may call.** A row says where it is good, and one that is not is `absent` here: "`plugin arena calls block.get on its own thread, which has
  no world`". So a plugin is one module for both, and no function of a game's has to ask who is calling it.
- **Its time is its own.** It has a `Watch` like a game's, at which the hub does not look. When another thread's module is late and the epoch moves,
  this one is asked at its next turn as all are, and goes on.
- **Everything of ours that waits there waits on the thread's bell** - `next`, a sleep, a socket, a request -, for as long as it was told to. That is
  the rule for whoever adds a function to its table; what cannot be woken by it (part 4 names one, on Windows) is a thread that is left behind.
- **It is ended in two steps**, at the stop and at an unload. First the word, at the moment that part 4 names - for a `plugin_main` at once, for a task when
  its time is over -: a flag beside the bell, and a ring. What waits comes back with an error, and so does what would begin to wait, and a program
  that listens to that ends by itself. A quarter of a second later the end: nothing is begun there any more, `late` is set to its count, and the epoch
  moves. What computes ends at its next turn, and a function of ours that it is in ends it as it returns.

**A generator's, on a worker** (part 3 asks the user for it): the same again, with fewer rows. The C interface cannot put an instance back as it was,
so there is a new one for each piece of work, out of the file that is mapped already; what that takes is number 4 of "What is to be measured". It has
the watch and a limit, for a `/reload` waits for every worker. Of WASI it has a clock that stands still and random numbers that are the seed's: a
language's library asks for both as it starts, and rule 12 lets nothing else in. The code is the same on every machine (`target`, in the settings),
and so are its numbers.

## Compiling, and what is kept of it

`wasmtime_module_new` makes machine code, `wasmtime_module_serialize` gives it as an ELF file, `wasmtime_module_deserialize_file` maps such a file. It
has no relocations, so its pages stay the file's, are read as they are run, and are **the same memory for every process that has mapped it**. The
first contents of a module's memory are mapped from it as well (Wasmtime's `code_memory.rs`, `cow.rs`).

- **When**: at the start, a task for each plugin on the hub's port of the workers (`base::Task`, by `submit_long`): read the module (`plugin.wasm` out of the plugin's archive, or the bare file: part 4), make its SHA-256,
  look for the machine code, map it or make it. `done` has the `Module`. For one that is loaded later, a thread of the hub's (part 4, "While it
  runs").
- **How long** [amz], Ryzen 9 3900X: 0.05 s for 39 KB of Rust, 1.9 s for 2.4 MB of Go. What the compiler used is given back behind it
  (`base::give_memory_back`).
- **Where**: the folder that `plugins.compiled` names, or `.compiled` in the folder of the plugins if it names none. (No plugin can be called that: an
  id has no dot. The server makes that folder when it has something to put there.) Any number of servers may share it.
- **Which**: `<SHA-256 of the module>-<the engine's version>-<hash of the settings>.cwasm`. The engine looks at version, settings and processor again
  as it loads one; whatever it refuses is compiled anew.
- **It is machine code, and taken at its word.** So a file is used only if it belongs to us, to root or to whoever owns the server's own program - who
  may write that may write this -, if nobody else may write it, and if its folder is like that too; else the module is compiled in memory, and the log
  says why. It is written under another name, brought to the disk (`base::sync_file`) and put in its place (`base::replace_file`): nobody sees half of
  one, and one that is mapped is never written to.
- **Where nobody may write** - a fleet's folder -, what lies there is used, and what does not is compiled in memory by each server for itself: a
  second or so at each start, and the code is there once a process instead of once a machine. The log says so, and names the way out:
- **`--compile-plugins=true`** fills the folder and ends. The settings are read as for a start, every plugin that is found is compiled, on all
  processors, and what belongs to no plugin there or to another engine is thrown away; a line is said for each, and the exit code is 0 if every one
  has its file now and 1 if not. No world is opened, and no port. It is a step of making an image, or a line for the user who may write there. (Nobody
  else throws anything away: a server of the version before may be starting from that folder.)
- **Forty that start at once** from a folder they may write do not compile one module forty times: whoever begins has the lock of a file
  (`base::lock_file`), and the others look again until it is there.

## From start to stop

What of a plugin's life ("Coming and going", part 4) is the engine's:

1. `main.cpp` has read the manifests; that needs no engine. There are none: nothing of all this happens.
2. Ahead of the workers: how much stack a thread gets, the word of the environment, the library opened, the engine made. It fails: no plugin can be
   loaded, and what that means is part 4's to say. The log says which file is missing.
3. The modules are compiled or mapped by the workers, while the world is opened. `Workers::drain` waits for the last, before the reactors listen.
4. Each game makes its instances on its own thread, behind everything they may ask it for: a store of its own - so that the end of one plugin is no
   other's -, the imports, the instance, `_initialize`, `plugin_start`. **A dimension that a data pack brings is a game like the others**: where there
   are thirty-one, there are thirty-one instances of each plugin.
5. One that is loaded later is mailed whole (`Parcel`), and made an instance of where a game's loop is in the middle of nothing. Two versions of one
   module may be there at once, each held by those who have an instance of it.
6. At the end a game lets its instances go on its own thread, ahead of the store of its stacks (`item::ThreadPatches`), as it goes itself. `main.cpp`
   lets go of modules and engine when the games and the plugins' threads have been joined. The exit code is the server's.

## What a plugin took

It is known in three layers, each dearer than the one before:

| | When | What is known | Whose |
|---|---|---|---|
| **Counted** | always | how often each call was made, and each delivery: an increment each | part 2 (`++in.calls`) |
| **Sampled** | in one loop of sixteen | how long each delivery took, from outside: two looks at the clock. `/plugin list` | part 4 |
| **Timed** | for as long as `/perf` records | every crossing, both ways | here |

The two that look at the clock ask one byte, which the game sets as its loop begins - 0, 1, 2 -: `enter` tests it, and `host<>`. So a crossing pays
for one test, however many of them there are.

**Timed**, for `/perf` (`server/profile.*`): as control goes from one side to the other the time is taken, and added to whoever had it, the module or
the server in its name. So a plugin's row says how long its own code ran, how long the server worked for it, how many deliveries it had and how many
calls it made. That is two looks at the clock a delivery and two a call, some 25 ns each: for ten seconds, not for always. What a plugin took stays
inside of the phase that it was called in: the rows say "of which".

**Memory**, at any time: `length_` of each instance. How much the collector holds of a Kotlin or Java plugin the C interface does not tell (52).

**Inside of a plugin**: the engine writes a map for `perf` (`wasmtime_config_profiler_set`), so that a flame graph has the module's functions by name.
Its own sampler (`wasmtime_guestprofiler_*`) could give an author a profile without `perf`; it wants an epoch that ticks, for as long as it runs.

**A debugger that steps** is GDB or LLDB on the server itself: with `wasmtime_config_debug_info_set`, and code that was not made faster, the engine
tells them which line of the plugin's source each of its instructions is (Wasmtime's `docs/examples-debugging-native-debugger.md`; not tried). That is
a server started for it - an option, `plugins.debug` -, with files of compiled code of its own and no limit on a call, for the game stands still while
somebody looks.

## Which features are on

The rule: **what no language of the next section writes, and nobody here has a use for, is off.** To switch something on later breaks no plugin; to
switch it off would.

| Feature | | Why |
|---|---|---|
| Bulk memory, sign extension, saturating conversions, multi-value, mutable globals, reference types | on | What LLVM 20 and Rust 1.87 write without being asked |
| SIMD, relaxed SIMD, extended constants | on | Whoever wants them asks for them (`-msimd128`), and they cost nobody else anything |
| Exceptions (those of WebAssembly 3.0) | on | Kotlin's `wasmWasi`, TeaVM since 0.15, C++ with wasi-sdk 33. The older kind the engine does not know |
| Garbage collection, typed function references | on | Kotlin, Java, OCaml, MoonBit's second target. A module that does not use it has no heap for it |
| Tail calls | on | OCaml; interpreters carried in a module |
| Wide arithmetic | on | 64 by 64 to 128 bits: hashes, and so hash maps |
| Threads, shared memory | **off** | An instance is one thread's. To the engine they are second tier |
| 64-bit memories | **off** | Every access would be checked, and an address across the border has 32 bits |
| A second memory | **off** | "Shortcuts": no language can use one |
| Components, and all that belongs to them | **off** | "Shortcuts" |
| Stack switching, custom page sizes, branch hints, compact imports | **off** | Unfinished, or second and third tier |

**The collector** (from 52) stops the module and copies all that is alive from one half of its heap into the other. Its authors wrote it for "creating
many small, disposable Wasm instances", which is "different from, say, a single long-lived server process", and for being right before being fast
(their article of 2026-07-20). To us that says: **the pause is a tick's, and it grows with what the plugin keeps**, not with what it throws away. And
the heap begins empty, and is collected again and again until it has grown: Java's word count took 2.7 s so, and 0.7 s with 64 MB at the start [amz].
How large it begins can be said from Rust (`gc_heap_initial_size`) and not from C: a change of some lines, to be proposed to Wasmtime. To be tried
until then: an array of the wanted size that the server makes, and lets go of, as the instance is made.

## Shortcuts that were looked at

- **A second memory, the server's, that modules read without a copy.** The engine can do it; no language can. Clang has since September 2026 a
  function that copies between two memories by their numbers, and its reviewer says "I don't think we even really support the multi-memory feature"
  (LLVM pull request 220111). Rust, Kotlin and the rest have not that much. And a copy from one memory into the other is what a call of ours does as
  well.
- **The server's pages mapped into the module's own memory, for reading.** Every language could follow a pointer there, a write would be a trap, and
  on Linux it is one `mmap`. It would save a microsecond for five hundred players, make the layout of our columns a promise to plugins, and show them
  whatever else lies in those pages. Decision 3 ("sees none of the server's") stands. An interface that says "your data lies at this address" leaves
  the door open.
- **Components and WIT.** They would give bindings for many languages for nothing. But from C a component is called with values that carry their type
  and the *names* of their fields (`wasmtime_component_val_t`: lists, records and strings on the heap). There is no unchecked way, and of the dynamic
  one a maintainer says that it "is horribly slow for a bunch of other reasons" (Wasmtime pull request 14468, 2026-10-04); what the typed way costs,
  which is Rust's alone, was not looked for. By JetBrains' word Kotlin's support is still changing. So: not on the border - and not beside it either,
  for two interfaces are two to keep. The table that part 2 writes can print a WIT file one day.
- **Functions of the server compiled into the module** ("compile-time builtins": a getter would be a load): for components only, and from Rust only.
- **No epochs for plugins that one trusts**: two kinds of machine code of each plugin, and the loop that never ends is always in the one that was
  trusted.
- **The engine in a process of its own**: a call would be two trips through the kernel.

## The languages

Size and time are of one article, one machine, one engine: [amz], 2026-12-02, Wasmtime 51, four programs, C = 1; the size is of a program that prints
a line. Versions are the newest of 2026-12-29.

| Language | Size | Time | Needs of the engine | Imports, exports, memory | State |
|---|---|---|---|---|---|
| C, C++ (clang 23, wasi-sdk 35) | 2.6 KB | 1.0 | nothing; exceptions if used | attributes `import_module`, `import_name`, `export_name`; pointers | Ripe. Bare: `clang --target=wasm32 -nostdlib`. C++ exceptions with wasi-sdk 33 and later |
| Rust 1.100 | 39 KB | 1.0 | nothing | `#[link(wasm_import_module)]`, `extern "C"`; pointers | Ripe. `wasm32-unknown-unknown` imports nothing by itself; a panic is a trap |
| Zig 0.17.1 | 59 KB | 0.9 | nothing | `extern "name" fn`, `export fn`; pointers | Good code; the language still changes with each version |
| TinyGo 0.45 | 79 KB without goroutines, 284 KB with | 1.4, 1.9 | some WASI, or none | `//go:wasmimport`, `//go:wasmexport`; `unsafe.Pointer` | Good, with a collector of its own. Its target without WASI (`wasm-unknown`) frees nothing unless told to (`-gc`) |
| AssemblyScript 0.28 | 7 KB | 3.2 | nothing | `@external`, `export`; `load<T>`, `store<T>` | Looks like TypeScript, and is not. Small releases, few people |
| Kotlin 2.5.0 | 12 KB | 2.1 with 64 MB of heap at the start, 3.0 without | collection, exceptions, some WASI | `@WasmImport`, `@WasmExport`; `kotlin.wasm.unsafe` | See below |
| Java, by TeaVM 0.17 | 13 KB | 1.8 so, 2.8 without | collection, exceptions, functions of its own | `@Import`; `ByteBuffer.allocateDirect` | See below |
| MoonBit 1.0 | not found | not found | nothing, or collection | `fn f() = "module" "name"`; its own memory | Called stable since 2026-11-26. Few people |
| OCaml (js_of_ocaml 6.5) | 41 KB | 1.8 | collection, exceptions, tail calls | not looked at | For who writes OCaml |
| Go 1.27 | 2.4 MB | 3.3 | WASI | `//go:wasmimport`, `//go:wasmexport`, `-buildmode=c-shared`; `unsafe.Pointer` | It runs. Megabytes for each instance, every function a state machine for the goroutines' sake: TinyGo instead |
| Swift 6.3 | 5.6 MB; 13 KB "embedded" | 1.6 | WASI | not looked at | The embedded kind has a part of the language |
| C# (NativeAOT-LLVM) | 846 KB | 1.3 | WASI | not looked at | An experiment of Microsoft's: 23 ms and 50 MB to start each instance. Not today |
| JavaScript (QuickJS, by Javy 9.1) | 1.4 MB | 39 | some WASI | by plugins of Javy's own | An interpreter in the module, for scripts that do little. It starts in 0.07 ms, for its start is kept in the file. Compilers of JavaScript are coming, and young |
| Python, Ruby | 8 and 17 MB | 30, 96 | WASI, or components | - | No |

**Kotlin, plainly.** It has become possible this year. With 2.5.0 (2026-12-02) Kotlin's WebAssembly is called stable; the target for us, `wasmWasi`,
writes today's exceptions by default, and JetBrains' own Gradle plugin runs it in Wasmtime since 2.4.20. What "stable" does *not* cover, by their own
words, is `@WasmImport` and `@WasmExport`, and the access to linear memory has to be opted into as unsafe: just the things that an SDK stands on. It
is twice as slow as Rust, three times with the heap that this engine starts with, and its collector stops the tick. A plugin that reacts to events and
keeps some thousand objects feels none of this. The author keeps the language and its standard library, and **no library of the JVM's**: no JDBC, no
Gson, nothing that comes as bytecode. Three things decide whether it can be promised, in the order they are to be tried:

1. **How it lends a buffer for good.** The inbox is lent once and for as long as the instance lives (part 2), and Kotlin takes back what it gave of
   linear memory as the scope ends that asked for it (`withScopedMemoryAllocator`). By its source (2.5.0, `MemoryAllocation.kt`) it does so in the
   `finally` of an inline function. So a coroutine that asks for the buffer inside of such a scope, and then waits for what never comes, never gets to
   that `finally`:

   ```kotlin
   private var inbox = Pointer(0u)

   private suspend fun lend(size: Int) = withScopedMemoryAllocator { memory ->
       inbox = memory.allocate(size)
       suspendCoroutine<Unit> { }                    // nobody ever goes on here: what was asked for stays given
   }
   fun lent(size: Int): Pointer {                    // in plugin_start, ahead of server.hello
       suspend { lend(size) }.startCoroutine(Continuation(EmptyCoroutineContext) { })
       return inbox
   }
   ```

   Nothing of it is internal to Kotlin, though the access to linear memory has to be opted into. What is left of the coroutine is garbage; the list of
   what is free has the piece as taken, so no later scope is given it. If the compiler does not let that through, `componentModelRealloc(0, 0, size)`
   is the second: what it gives is good until it is handed back, and WASI's adapter lives by that (a comment in the same file) - but the annotation to
   be opted into says that nobody is to call it. **A second buffer, lent in the same way, is where answers are written to** (`out`, `cap`): a scope
   for each call would make half a dozen objects each time. If neither way held, the border would have to be another one for Kotlin alone, and then it
   is not promised.
2. **How a record reads.** `Pointer` is a value class over a number, and its `loadInt` and `loadLong` are one instruction each (`MemoryAccess.kt`); a
   real number is `Double.fromBits` of a `Long`. So a view of a row - a value class with a getter for each field - should make no object, and what of
   a row is numbers cost Kotlin what it costs Rust. Text will not: no instruction copies from linear memory into an array of the collector's, so a
   string goes over a byte at a time and is then made into letters of sixteen bits.
3. **How long the collector stops the tick.** All three are number 9 of "What is to be measured".

**`delay` of kotlinx.coroutines would end the instance**: that library runs its loop as an exported function ends, and sleeps there by `poll_oneoff`
until nothing waits any more (`wasmWasi/src/EventLoop.kt`, its `master` of 2026-12-29). So an SDK brings a dispatcher of its own, whose `delay` is a
timer of part 4's.

**Java, plainly.** TeaVM's output is made for a JavaScript host. It does run in Wasmtime, "with a few functions of my own" [amz], and an SDK would
bring those. But its authors *removed* their WASI backend this May - it "failed to gain any adoption" (the notes of 0.14.0) -, and no later note
speaks of other hosts than the browser. Its class library is a part of the JDK's; what is reflected has to be announced. GraalVM's compiler to
WebAssembly writes a JavaScript file beside its module and needs it (its documentation, 25.1). So Java is an experiment, and its upkeep would be ours;
Kotlin is the road to offer to whoever comes from Bukkit.

**The engine takes whatever fits.** Which languages get an SDK, and in which order, is part 4's.

## Windows

The same library for the same calls: the archive for Windows has a `wasmtime.dll` of 21 MB that needs nothing but the system (its imports, 48.0.12 and
52.0.1). `LoadLibrary` opens it, and across a C interface it does not matter that Microsoft's compiler made it and MinGW's the server. Of the two
there are it is the better one: the engine's authors keep that target in their first tier and the MinGW one in their second (their
`docs/stability-tiers.md`).

- `elaine.exe` stays one file that is copied and run. Who wants plugins lays the DLL beside it.
- Traps come by a vectored exception handler instead of signals. `base/platform_win.cpp` gains the functions of "Where it lives"; how much stack a
  thread gets is the linker's to write there ("The stack"), and a path below a folder is walked a piece at a time.
- The first contents of a memory are copied there and not mapped (Wasmtime's `sys/windows/vm.rs`: `MemoryImageSource` has none).
- Who may write the file of compiled code is not a question of an owner and three bits there: not looked at.
- **None of this has been tried on Windows**, and is said to be unverified until somebody has (`platforms.md`).

## What it costs a server

| | How much | |
|---|---|---|
| A server without plugins | nothing | the library is not opened |
| The engine, opened and made | 0.44 MB of its data, twenty-seven thousand relocations, and what it allocates | the first two read off the file; time and the rest to be measured |
| Its code, and that of every plugin | as many pages of the files as are run, **once for all servers of the machine** | mapped, never written |
| An instance | what it has written to, in pages of 4 KiB, and the engine's record of it | tens to hundreds of KiB for Rust or C, megabytes for Go or a grown Kotlin heap: to be measured |
| Address space | 4 GiB and 64 MiB an instance, of 128 TiB; 16 MiB a thread | twelve plugins in thirty-one dimensions: 1.5 TiB, which is nothing but numbers |
| A plugin's own thread | an instance more, and what its stack was used for | asleep it costs nothing else |
| An event that nobody hears | one bit | part 2 |

**Many small servers** - one dimension, a dozen plugins, forty processes on a machine: a process's own are the second row and the fourth. If the
second turns out to hurt, the same archive has the library without a compiler (`min/`: 0.83 MB in all, 15 KB of data). It would run what the other
compiled - to be tried -, and has no collector: no Kotlin.

## Keeping it safe

A plugin is put there by whoever runs the server. So the wall stands **for the mistakes of a friend first**: a plugin that is wrong does not take the
server along. Whether it also holds an enemy depends on the engine being up to date:

- Between 2025-10-07 and 2026-12-17 Wasmtime published ninety-six advisories (counted in the notes of 36 to 52), seventy of them since September. By
  their titles, about ten could be reached the way it is used here - a plain module, Cranelift, x86-64, called from one thread. They are of two kinds:
  a module that ends the process, and wrong machine code for a function of absurd size. All others are of its WASI, its HTTP, components, Winch,
  asynchronous calls, the pool: **what is left out above is left out here as well.**
- So many is what a project looks like that is searched and says what is found. WAMR's notes for the same months have a dozen of the same kind, for
  far less code.
- For us that means a release within days of theirs, two or three a month as it goes now. It is a line in the lock, and the tests of this layer are
  the proof.
- A mistake in the engine's own code ends the process (its C library is built so: Wasmtime's `crates/c-api/CMakeLists.txt`). That is the risk that
  stays.

## Where the facts are from

Looked at on 2026-12-29. A file of a project's source is of the version named beside it.

- [amz] "Go Is the Wrong Language for WASM", Stephan Schmidt, 2026-12-02: `www.amazingcto.com/go-is-the-wrong-language-for-wasm/`. One core of a Ryzen
  9 3900X, Wasmtime 51.
- [frank] Frank Denis, "Performance of WebAssembly runtimes in 2026", 2026-06-23 (Ryzen AI 9 HX 470 at 2 GHz), and "clever-wasm, a new WebAssembly
  runtime", 2026-12-15 (Ryzen 7700): `00f.net`.
- [iso] `github.com/contour-terminal/isoline`: `docs/performance.md`, `docs/design/typed-host-calls.md`, pull request 394, issue 416. A competitor
  measuring Wasmtime, with the method written out.
- Wasmtime: `github.com/bytecodealliance/wasmtime` - `RELEASES.md` of the branches 36 to 52, the pull requests by their numbers, `docs/`,
  `crates/c-api`, `crates/wasmtime`, `crates/wasi` -, and the archives of 48.0.12 and 52.0.1, unpacked and read, not run. "GC and Exceptions in
  Wasmtime": `bytecodealliance.org/articles/wasmtime-gc`, 2026-07-20. How many threads tokio makes: `docs.rs/tokio` (1.55.1,
  `runtime::Builder::worker_threads`).
- WAMR 2.4.6, WasmEdge 0.19.0, Wasmer 7.6.0: their source and release notes. Packages: `repology.org`, `archlinux.org`, `packages.debian.org`,
  `packages.msys2.org`.
- Kotlin: `kotlinlang.org/docs/` (`whatsnew25.html`, `whatsnew2420.html`, `wasm-faq.html`, `wasm-wasi.html`) and its source, v2.5.0
  (`libraries/stdlib/wasm/src/kotlin/wasm/unsafe/`); `github.com/Kotlin/kotlinx.coroutines`. TeaVM: the release notes of 0.14 to 0.17. GraalVM:
  `graalvm.org/latest/reference-manual/web-image`. Go: its source, 1.27.5.
- The system: pthread_create(3), pthread_setattr_default_np(3), openat2(2), as `man7.org` has them.

## Where the parts met

What the second round changed here. No ruling is left unfollowed; two needed something more to come true, and are marked.

| Matter | This file said | It says now |
|---|---|---|
| How deep modules lie in one another | at least four, as far as eight megabytes go; nobody had asked where a thread's stack comes from | eight (part 2), on sixteen megabytes that the server asks for |
| When one that hangs is ended (*marked*) | "within a quarter of a second behind the limit" - but the hub could be late twice, and that made it half a second | a quarter: having seen a call begin, the hub sleeps no longer than until it would be late |
| The limits | two seconds; thirty while loading | part 4's: `plugins.call_ms`, ten seconds for a start |
| The server's own time in a call (*marked*) | the wait for another dimension did not count | nothing that the table marks as long counts - up to ten times the limit, all together |
| What is called of a module | exports, found by their names | one door: `plugin_start`, `plugin_call`, `plugin_main` for a thread (part 2; the name is part 4's) |
| The name of an import | one for all of them | the area and the word |
| A function that the server has not | the plugin does not load | it loads, and a call of it ends the instance |
| Ending a module from a function of ours | the function returned false | `in.trap(words)`, looked at in one place |
| After a trap | part 4's to say | never entered again, and given up while frames of it lie on the stack |
| Whose thread an instance may be | a game's | a plugin's own too: the same watch, ended by a bell and an epoch; WASI's files and sleep, ours as well |
| The files of compiled code | "beside the plugins" | `.compiled` there, or `plugins.compiled`; whose file is believed; what `--compile-plugins` does and throws away; a folder that nobody may write |
| What a plugin costs | timed while `/perf` records | that is the third of three layers |
| How Kotlin lends a buffer | "the first thing to try", by a function that nobody is to call | a coroutine that nobody resumes; that function second |

## The order to build it in

Each step leaves the server whole. Steps 1 to 3 need no other part.

1. **The prototype**: a program beside the server and no part of it - the library, a module written as text (`wasmtime_wat2wasm`), one of Rust, one of
   Kotlin, and the first nine numbers of the next section. Of Kotlin first of all whether the buffer stays lent. It decides whether the rest is built,
   and ends with those numbers in this file.
2. **`src/wasm` and its tests**: opening the library, engine, module, instance, `range`, `deliver`, the rows. `tests/unit/wasm_test.cpp` writes its
   modules as text, so no toolchain is needed: a call each way; every kind of trap, and the instance beside it untouched; an address at the last byte,
   behind it, and one that runs over; a memory that grew; eight modules in one another, each with its megabyte used up, on a thread of sixteen; one
   that is entered again with too little left, and lives; one that traps in its inner call, and whose outer one ends without a line of it having run;
   an import that is not there, called and not called, and one of another type; a hundred instances made and let go. On `release` and on `dev`.
3. **The files of compiled code**: found; refused (another version, another owner, cut short); written by two at once; a folder that nobody may write;
   `--compile-plugins`.
4. **One that does not return**: the watch, the hub's look at it, the limit. A plugin loops in an event: the tick goes on, no other dimension ever
   stopped, the log names it, and the server leaves with 0. One that fills thirty boxes is not ended, nor one whose line waits for another dimension;
   one that fills boxes for ever is. One that hangs inside of another's call takes only itself along.
5. **In the server**: `main.cpp`, the games' instances and their stacks, WASI's few functions, the end. A scenario with two dimensions and a plugin
   that only counts; and one without a plugin that finds the library not opened (`/proc/<pid>/maps`). `wasm` joins the layers that AGENTS.md names,
   and the three rows above the table of who owns what.
6. **`/perf`**: the plugins' rows.
7. **Windows**: the functions of the system, the cross build; then somebody's machine.
8. **A plugin's own thread**, ahead of 7 and with part 4's sixth step: `absent` for what has no world, WASI's files and its sleep, the two steps of
   its end. One that sleeps for an hour, one that computes for ever and one that waits for a socket: the server leaves in time, and with 0. A path
   that leads out of its folder, in every way that those three advisories name.

The first events of part 2 come behind step 5, and with them everything there is to see.

## What is to be measured

A release build, one machine, the user's to run. The prototype's are the first nine; what would break the choice stands behind each.

1. Server → module and module → server, unchecked, with no argument and with six; a hop in and out inside of a call. *More than 40 and 15 ns:
   something is done wrong, or it is another engine.*
2. The same module with epochs and without: a loop over an array, a function called in a loop, an ordinary handler of an event. *More than 15 %.*
3. Opening the library and making the engine: the time, and the memory that is the process's own. Without a compiler as well. *More than 10 ms or 5
   MB: the small library.*
4. Mapping a compiled module, making an instance, `_initialize`: time and memory, for Rust, C++, TinyGo, Kotlin.
5. Compiling the four: the time, the most memory, what is left of that behind `give_memory_back`. *If much is left: compile in a process of its own.*
6. Forty processes with twelve plugins each: the memory of one by its share (`Pss`), the time until it is ready. *This is the user's own case.*
7. A trap, with its names; a loop, from the limit to the next tick.
8. All of it built with AddressSanitizer: not a word, exit code 0, with threads that enter a module and end. *If not: `signals_based_traps` off in
   `dev`.*
9. Kotlin, in this order: whether a buffer that was lent once is still its own after a thousand scopes and a collection; a row of ten numbers read and
   one written, and a name of twelve letters, beside the same in Rust, with what garbage that makes; the longest pause with 1, 5 and 20 MB alive, with
   the heap as it begins and with a larger one. *What the answer to question 3 rests on.*
10. In the server: a tick with a dozen plugins that each hear a common event, five hundred players walking.
11. How much of a game's stack was ever used: its `Rss` in `/proc/<pid>/smaps` when the whole suite has run with part 2's *restless* module, in
    `release` and in `dev`. *That module needs next to none itself; more than eight megabytes, which are reckoned for the server's part: the sixteen
    are not enough.*
12. A plugin's own thread: what it takes asleep; from the word to its end, for one that sleeps and one that computes.

## What this needs of the other parts

What the first round asked for has been answered. Of the border (2) and of the surface (3) nothing is left: the table marks a function that takes long
and where a call is good, a call that cannot go deeper is no failure, and every count and every box has a most of its own. What it asked **of a plugin's life
(4)** in the second round is answered there too (its options and "Where it all lies", its limits, "What takes long", its languages), and stands here for the record:

- In its list of options: `plugins.compiled`, `plugins.debug`; among the ways to start: `--compile-plugins=true`; where it all lies: `.compiled`.
- Beside the limit for a call, the ten times of it that all of a call may take, the server's time with it.
- A bound on memory is a bound on each of two things where a language has a collector: its memory and its heap.
- What waits on a plugin's own thread waits on that thread's bell, and nothing there waits on anything else. Which calls are good there is its list,
  of which the table's mark is made.
- An SDK for Kotlin brings the opt-ins, the two buffers and a dispatcher of its own; one for Java TeaVM's own functions.

## Questions for the user

1. **May the engine come as a binary of its makers, pinned by its hash, instead of as a system package?** No system that `install.sh` knows has a
   package of the library. *Yes* (recommended): one tool and one lock file, the same on Arch, Fedora, Debian and Windows, and we follow the security
   releases ourselves. *No*: Rust becomes a requirement for building the server, or plugins exist only where a package does.
2. **The newest release, or the long-term one?** *The newest, from 52 on, until 60 comes in August 2027, then that* (recommended): Kotlin's garbage in
   circles is freed; once a month a version is moved. *48 at once*: nothing but security fixes until August 2028, and Kotlin and Java leak what refers
   to itself - which a match of twenty minutes never notices, and a survival world does.
3. **Are Kotlin and Java promised, or allowed?** *Allowed, until number 9 above is measured* (recommended) - whether a Kotlin module can lend its
   buffer, how it reads a row, how long its collector stops the tick: the features are on from the first day, and whoever tries it can. *Promised*: an
   SDK that rests on what JetBrains does not call stable. *Given up*: then WAMR, which is smaller and built by our own compiler, deserves a look of
   its own before anything is built.
4. **Is a plugin a friend who errs, or an enemy?** *A friend* (recommended, and what is designed above): the walls are real, and nobody is promised
   that strangers' modules may run on a machine that matters. *An enemy*: then compiling gets a process of its own as well, and there is a rule for
   how fast a security release has to be out.
5. **A library of 30 MB beside a server of 38, for those who use plugins: is that all right?** The one without a compiler is 1.1 MB, but then somebody
   has to compile the plugins beforehand, and there is no Kotlin.

## Not looked at

- Anything on this machine: nothing was run, built or measured. Read and not tried: whether `target` with the host's own triple makes files that the
  same engine takes; whether the small library loads what the large one made; whether an array of the server's makes the collector's heap larger for
  good; whether a Kotlin module needs anything called but what it exports, and whether its compiler takes the coroutine that keeps a buffer; whether
  AddressSanitizer leaves the stack as large as `stack_for_threads` says.
- How a Java module lends its inbox: TeaVM has `ByteBuffer.allocateDirect`, and what becomes of such a buffer was not read.
- ThreadSanitizer (the build by hand that `dimensions.md` describes): it knows nothing of what compiled code reads and writes, and has its own idea of
  where memory may lie.
- Pulley, the engine's own interpreter, for a machine that forbids executable memory. ARM: the server is x86-64.
- V8's and SpiderMonkey's embedding as they are today; Wasmer's collection; wasm2c's speed in numbers.
- What large pages would do for a module's memory. The engine's own debugger for modules (since version 44, by its command line).
- Lua, Luau and other small interpreters as modules: size and speed not found. Scala, Dart, Haskell, D, Nim.
