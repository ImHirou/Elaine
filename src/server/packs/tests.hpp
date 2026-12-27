// SPDX-License-Identifier: GPL-3.0-or-later
// The tests that data packs bring: `test_environment/*.json` and `test_instance/*.json`, read once, as the server starts
// (RegistryDataLoader.WORLD_REGISTRIES) - into server/tests/registry.hpp, whose they are from then on.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "server/packs/resources.hpp"
#include "server/tests/registry.hpp"

namespace server::packs {

// All there are, the jar's among them, in the registry's order. What is wrong is named in the log and left out: a test of an
// environment that is not there is none. False: no pack touches either kind, and what there is is the jar's.
bool read_tests(const Resources& all, std::vector<TestInstance>& out);

// One of each, as the tag its JSON stands for (TestEnvironmentDefinition.DIRECT_CODEC, GameTestInstance.DIRECT_CODEC). `named`:
// an environment by its identifier in full; null: there is none. False, with `why`.
using NamedEnvironment = std::shared_ptr<const TestEnvironment> (*)(void* ctx, std::string_view id);
bool read_environment(nbt::Tag tag, TestEnvironment& out, NamedEnvironment named, void* ctx, std::string& why);
bool read_test(nbt::Tag tag, TestInstance& out, NamedEnvironment named, void* ctx, std::string& why);

}  // namespace server::packs
