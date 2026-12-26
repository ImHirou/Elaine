// SPDX-License-Identifier: GPL-3.0-or-later
// What a build with sanitizers does unless ASAN_OPTIONS or UBSAN_OPTIONS say otherwise. It is part of every executable of such a
// build (CMakeLists.txt, mc_executable) and not of the library: nothing refers to these, and of an archive a linker takes only
// what somebody refers to.
//
// Undefined behaviour ends the program, with the stack it was found in: where it is a trap (MC_SANITIZE_TRAP) that is a signal,
// SIGILL, which ASan has to be told to take. And what was never given back is looked for as the program ends.
extern "C" {
__attribute__((visibility("default"), used)) const char* __asan_default_options() { return "detect_leaks=1:handle_sigill=1"; }
__attribute__((visibility("default"), used)) const char* __ubsan_default_options() {
    return "halt_on_error=1:print_stacktrace=1";
}
}
