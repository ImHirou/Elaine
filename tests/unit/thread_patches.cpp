// SPDX-License-Identifier: GPL-3.0-or-later
// The patch store of the tests' thread. A server's thread that runs a game makes its own (main.cpp);
// the tests have no game, and their only thread holds stacks from the first test to the last. Made
// at static initialization and let go at exit, as the one store of the process was: no test keeps a
// stack in a static of its own.
#include "item/components.hpp"

namespace {

struct TestThreadPatches {
    item::Patches store;
    item::ThreadPatches installed{store};
} the_tests_patches;

}  // namespace
