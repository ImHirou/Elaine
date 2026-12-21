# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)
project(elaine VERSION 0.1.0 LANGUAGES CXX)

# ---------------------------------------------------------------------------- options
# The project's name appears here (and in docs) only; sources use layer namespaces, so renaming the
# project is a one-line change.
set(MC_EXE "elaine" CACHE STRING "Name of the server binary")
set(MC_ARCH "x86-64-v3" CACHE STRING
    "-march baseline. x86-64-v3 = AVX2+BMI2+FMA (Haswell/Zen1 and newer). 'native' = this machine only")
option(MC_LTO "Link-time optimization in optimized builds" ON)
option(MC_LTO_CACHE "Keep what LTO compiled between links (GCC 15+): a link redoes only what an edit reached" ON)
option(MC_PCH "Precompiled headers: server/game.hpp for the files of the game, gtest for the unit tests" ON)
option(MC_TESTS "Build unit tests" ON)
option(MC_BENCH "Build micro-benchmarks" ON)
option(MC_FRAME_POINTERS "Keep frame pointers (cheap, makes perf call graphs reliable)" OFF)
set(MC_SANITIZE "" CACHE STRING "Sanitizers for dev builds, e.g. address,undefined")
set(MC_DEBUG_LEVEL "1" CACHE STRING
    "-g level of sanitizer builds: 1 = functions and lines, all a sanitizer report reads; 2 = locals and types too, for gdb")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)          # gnu++23: #embed, __attribute__((assume)), statement attributes
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Linux is what the server is built for and measured on; Windows runs it (docs/conventions/platforms.md).
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Windows)$" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  message(FATAL_ERROR "Linux or Windows on x86-64: the network has a backend for these two, and the hot paths use AVX2/BMI2/AES-NI")
endif()
if(WIN32)
  if(NOT MINGW)
    message(FATAL_ERROR "On Windows the compiler is MinGW-w64's GCC - MSYS2's UCRT64 (install.ps1) or a cross-compiler "
      "(the windows-cross preset): the code is gnu++23 with GCC's attributes and #embed, which MSVC does not have")
  endif()
  enable_language(RC)  # the manifest every executable carries (src/base/windows.rc)
  if(MC_SANITIZE)
    message(STATUS "MC_SANITIZE=${MC_SANITIZE} is left out: MinGW-w64's GCC has no sanitizers (the dev preset is a debug build here)")
    set(MC_SANITIZE "")
  endif()
endif()

# ---------------------------------------------------------------------------- flags
add_library(mc_flags INTERFACE)
target_compile_options(mc_flags INTERFACE
  -march=${MC_ARCH}
  -maes -mpclmul                      # not implied by x86-64-v3; AES-CFB8 needs AES-NI
  -Wall -Wextra -Wshadow -Wno-unused-parameter
  -fno-math-errno -fno-trapping-math  # NOT -ffast-math: game physics must match vanilla's IEEE results
  -ffp-contract=off                   # ...which also rules out fusing a*b+c into an FMA: Java never does
)
if(WIN32)
  # Windows 10's API. One file to copy: the compiler's runtime and the libraries are linked in. A thread's
  # stack as large as Linux gives one (the default here is 1 MiB, and world generation is deep).
  target_compile_definitions(mc_flags INTERFACE _WIN32_WINNT=0x0A00)
  # GCC aligns a stack only to 16 bytes on Win64 and still moves 32-byte values to it with the aligned
  # instruction (PR target/54412): an access violation wherever the stack happens to be at 16 mod 32 - a
  # Task passed by value was thirteen such places. The assembler is told to write every such move as the
  # unaligned one, which costs nothing on a CPU with AVX2; at link time too, where LTO makes the code.
  target_compile_options(mc_flags INTERFACE -Wa,-muse-unaligned-vector-move)
  target_link_options(mc_flags INTERFACE -static -Wl,--stack,8388608 -Wa,-muse-unaligned-vector-move)
else()
  target_compile_options(mc_flags INTERFACE -fno-plt -fno-semantic-interposition -fvisibility=hidden)  # (ELF's)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(mc_flags INTERFACE -Wno-c23-extensions)  # #embed in C++23 mode
endif()
if(MC_FRAME_POINTERS)
  target_compile_options(mc_flags INTERFACE -fno-omit-frame-pointer -g)
endif()
if(MC_SANITIZE)
  # No vptr check: it needs RTTI, which the server is built without; the tests (built with RTTI)
  # would then ask for typeinfo of server classes that has never been emitted.
  # -g1 unless asked otherwise: a report's frames need functions and line tables, and the rest of -g is
  # 7-20% of a compile (game.cpp 6.8 -> 6.3 s, entity_test.cpp 10.0 -> 8.0 s). It stands after the -g of
  # CMAKE_CXX_FLAGS_DEBUG on the command line, and of several -g options the last is the one that counts.
  target_compile_options(mc_flags INTERFACE
    -fsanitize=${MC_SANITIZE} -fno-sanitize=vptr -fno-omit-frame-pointer -g${MC_DEBUG_LEVEL})
  target_link_options(mc_flags INTERFACE -fsanitize=${MC_SANITIZE})
endif()
target_include_directories(mc_flags INTERFACE ${CMAKE_SOURCE_DIR}/src)

# Server code is built without exceptions and RTTI (smaller, faster, and LuaJIT unwinding through
# C++ frames is off the table anyway). Tests keep the defaults because GoogleTest wants them.
add_library(mc_core_flags INTERFACE)
target_compile_options(mc_core_flags INTERFACE -fno-exceptions -fno-rtti)

if(MC_LTO AND NOT MC_SANITIZE AND CMAKE_BUILD_TYPE MATCHES "Release|RelWithDebInfo")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT mc_ipo OUTPUT mc_ipo_msg)
  if(mc_ipo)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
  else()
    message(WARNING "LTO not available: ${mc_ipo_msg}")
  endif()
endif()

# An LTO link compiles the whole program again. With a cache GCC keeps the code it made of each partition
# and compiles only the partitions an edit reached - the server, linked alone on four cores, 10.3 s without:
# 0.6 s when nothing changed, 5.6 s after an edit in item_entities.cpp, 9.6 s after one in game.cpp. The
# binary is the one a link without the cache makes, byte for byte. One directory per binary (their
# partitions have nothing in common), made before every link: lto-wrapper stops at a missing directory
# instead of making it, and a cache is a thing people delete.
function(mc_lto_cache target)
  if(MC_LTO_CACHE AND CMAKE_INTERPROCEDURAL_OPTIMIZATION AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
     AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
    set(dir ${CMAKE_BINARY_DIR}/lto-cache/${target})
    add_custom_command(TARGET ${target} PRE_LINK COMMAND ${CMAKE_COMMAND} -E make_directory ${dir} VERBATIM)
    target_link_options(${target} PRIVATE -flto-incremental=${dir})
  endif()
endfunction()

# ---------------------------------------------------------------------------- dependencies
find_package(PkgConfig REQUIRED)
# mc_pkg(<name> <module>): the target pkg::<name>. On Windows it is the static library, with what its .pc
# file says a static link needs (libdeflate's wants a macro undefined, OpenSSL's a handful of system
# libraries); elsewhere it is PkgConfig::<name> as pkg_check_modules makes it.
function(mc_pkg name module)
  pkg_check_modules(${name} ${ARGN} IMPORTED_TARGET ${module})
  if(NOT ${name}_FOUND)
    return()
  endif()
  if(WIN32)
    add_library(pkg::${name} INTERFACE IMPORTED)
    target_include_directories(pkg::${name} INTERFACE ${${name}_STATIC_INCLUDE_DIRS})
    target_compile_options(pkg::${name} INTERFACE ${${name}_STATIC_CFLAGS_OTHER})
    target_link_directories(pkg::${name} INTERFACE ${${name}_STATIC_LIBRARY_DIRS})
    target_link_libraries(pkg::${name} INTERFACE ${${name}_STATIC_LIBRARIES})
  else()
    add_library(pkg::${name} ALIAS PkgConfig::${name})
  endif()
  set(${name}_FOUND TRUE PARENT_SCOPE)
endfunction()
if(WIN32)
  # No liburing (the reactor's backend is the system's completion ports) and no libcurl (the one request
  # is WinHTTP's).
  set(OPENSSL_USE_STATIC_LIBS TRUE)
  set(MC_SYSTEM_LIBS ws2_32 mswsock winhttp synchronization winmm)
  set(MC_CRYPTO_LIBS bcrypt)  # what a static libcrypto takes its random bytes from
  set(MC_PLATFORM_SOURCES src/base/platform_win.cpp src/server/session_auth_winhttp.cpp)
else()
  mc_pkg(URING liburing>=2.4 REQUIRED)
  find_package(CURL REQUIRED)
  set(MC_SYSTEM_LIBS pkg::URING)
  set(MC_HTTP_LIBS CURL::libcurl)
  set(MC_PLATFORM_SOURCES src/base/platform_linux.cpp src/server/session_auth_curl.cpp)
endif()
mc_pkg(DEFLATE libdeflate REQUIRED)
mc_pkg(YYJSON yyjson REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------- generated tables
# src/proto/gen/v<protocol>/ is Mojang's data: tools/mcgen makes it from the jar on every machine, and
# git keeps only its lock (v<protocol>.sha256). The directory current.hpp names must be there, and -
# checked before anything is compiled, on every build - be what the lock says: after a pull that moved
# the lock, a build stops and says so instead of compiling against the tables of another commit.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(STRINGS ${CMAKE_SOURCE_DIR}/src/proto/gen/current.hpp mc_gen_line REGEX "#define PROTO_GEN_DIR ")
string(REGEX REPLACE ".*\"(.+)\".*" "\\1" MC_GEN_DIR "${mc_gen_line}")
if(NOT IS_DIRECTORY ${CMAKE_SOURCE_DIR}/src/${MC_GEN_DIR})
  message(FATAL_ERROR "src/${MC_GEN_DIR}/ is not there: it is generated from Mojang's jar, not kept in git.\n"
    "Run ./install.sh (Windows: install.ps1) - everything, once - or: python3 tools/mcgen/mcgen.py setup")
endif()
option(MC_GENERATED_CHECK "Stop a build whose generated tables are not what their lock says" ON)
if(MC_GENERATED_CHECK)
  add_custom_target(generated_check
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/mcgen/mcgen.py check --quiet
    COMMENT "Generated tables against their lock" VERBATIM)
endif()
function(mc_needs_generated target)
  if(MC_GENERATED_CHECK)
    add_dependencies(${target} generated_check)
  endif()
endfunction()

# ---------------------------------------------------------------------------- targets
# The files of the game itself, each of which includes server/game.hpp: two seconds of parsing (the
# standard library, the generated tables, every part of the game's state) that MC_PCH makes once, as a
# precompiled header - 2.7 s -> 1.1 s for chat.cpp, 2.1 s -> 0.5 s for time.cpp (gcc 16.2, 2026-11-22).
# The other files of the core compile without it, as they would without the option.
set(MC_GAME_SOURCES
  src/server/block_actions.cpp
  src/server/block_entities.cpp
  src/server/block_shapes.cpp
  src/server/openables.cpp
  src/server/signals.cpp
  src/server/wire.cpp
  src/server/diodes.cpp
  src/server/switches.cpp
  src/server/shelves.cpp
  src/server/stations.cpp
  src/server/bookshelves.cpp
  src/server/ender_chests.cpp
  src/server/jukeboxes.cpp
  src/server/campfires.cpp
  src/server/brewing.cpp
  src/server/lecterns.cpp
  src/server/shulker_boxes.cpp
  src/server/speleothems.cpp
  src/server/geysers.cpp
  src/server/bells.cpp
  src/server/game_master.cpp
  src/server/beacons.cpp
  src/server/vaults.cpp
  src/server/enchanting.cpp
  src/server/hives.cpp
  src/server/command_blocks.cpp
  src/server/cauldrons.cpp
  src/server/anvil.cpp
  src/server/brushing.cpp
  src/server/statues.cpp
  src/server/fire.cpp
  src/server/sculk.cpp
  src/server/dripleaf.cpp
  src/server/decorated_pots.cpp
  src/server/detectors.cpp
  src/server/pistons.cpp
  src/server/rails.cpp
  src/server/hoppers.cpp
  src/server/dispensers.cpp
  src/server/double_plants.cpp
  src/server/crops.cpp
  src/server/attached.cpp
  src/server/candles.cpp
  src/server/clicked.cpp
  src/server/growers.cpp
  src/server/conduits.cpp
  src/server/ice.cpp
  src/server/water_plants.cpp
  src/server/trees.cpp
  src/server/bone_meal.cpp
  src/server/pots.cpp
  src/server/golems.cpp
  src/server/heads.cpp
  src/server/eggs.cpp
  src/server/beds.cpp
  src/server/block_updates.cpp
  src/server/chat.cpp
  src/server/chunks.cpp
  src/server/commands.cpp
  src/server/entity_tags.cpp
  src/server/explosion.cpp
  src/server/buckets.cpp
  src/server/falling.cpp
  src/server/fluids.cpp
  src/server/game.cpp
  src/server/travel.cpp
  src/server/portals.cpp
  src/server/errands.cpp
  src/server/portal_blocks.cpp
  src/server/inventory_actions.cpp
  src/server/item_entities.cpp
  src/server/persist.cpp
  src/server/physics.cpp
  src/server/mobs.cpp
  src/server/goals_idle.cpp
  src/server/goals_animals.cpp
  src/server/goals_attack.cpp
  src/server/goals_target.cpp
  src/server/mob_animals.cpp
  src/server/mob_armadillo.cpp
  src/server/mob_blaze.cpp
  src/server/mob_enderman.cpp
  src/server/mob_hoglins.cpp
  src/server/brains.cpp
  src/server/behaviors_core.cpp
  src/server/behaviors_fight.cpp
  src/server/mob_monsters.cpp
  src/server/mob_mites.cpp
  src/server/mob_shulker.cpp
  src/server/interact.cpp
  src/server/players.cpp
  src/server/saved_tags.cpp
  src/server/signs.cpp
  src/server/spawn_eggs.cpp
  src/server/spawn_rules.cpp
  src/server/spawners.cpp
  src/server/spawning.cpp
  src/server/transformers.cpp
  src/server/time.cpp
  src/server/weather.cpp
  src/server/locate.cpp
  src/server/maps.cpp
)
add_library(core STATIC
  ${MC_GAME_SOURCES}
  src/base/log.cpp
  src/base/java_number.cpp
  src/base/workers.cpp
  ${MC_PLATFORM_SOURCES}
  src/proto/wire.cpp
  src/proto/frame.cpp
  src/proto/static_data.cpp
  src/nbt/nbt.cpp
  src/nbt/snbt.cpp
  src/nbt/ops.cpp
  src/text/component.cpp
  src/text/text.cpp
  src/text/nbt_text.cpp
  src/crypto/cfb8.cpp
  src/crypto/auth.cpp
  src/net/reactor.cpp
  src/server/settings.cpp
  src/server/session_auth.cpp
  src/world/block.cpp
  src/world/section.cpp
  src/world/light.cpp
  src/world/chunk.cpp
  src/world/chunk_codec.cpp
  src/world/chunk_io.cpp
  src/world/region.cpp
  src/world/store.cpp
  src/world/ticks.cpp
  src/world/fluid.cpp
  src/world/gen_chunk.cpp
  src/world/gen_pipeline.cpp
  src/world/generator.cpp
  src/world/dimension.cpp
  src/world/collide.cpp
  src/worldgen/random.cpp
  src/worldgen/noise.cpp
  src/worldgen/density.cpp
  src/worldgen/climate.cpp
  src/worldgen/aquifer.cpp
  src/worldgen/terrain.cpp
  src/worldgen/material.cpp
  src/worldgen/carver.cpp
  src/worldgen/java_hash.cpp
  src/worldgen/jmath.cpp
  src/worldgen/region.cpp
  src/worldgen/feature.cpp
  src/worldgen/nether_feature.cpp
  src/worldgen/end_feature.cpp
  src/worldgen/tree.cpp
  src/worldgen/cave.cpp
  src/worldgen/template.cpp
  src/worldgen/structure.cpp
  src/worldgen/starts.cpp
  src/worldgen/beard.cpp
  src/worldgen/pieces.cpp
  src/worldgen/mineshaft.cpp
  src/worldgen/stronghold.cpp
  src/worldgen/fortress.cpp
  src/worldgen/monument.cpp
  src/worldgen/mansion.cpp
  src/worldgen/end_city.cpp
  src/worldgen/template_pieces.cpp
  src/worldgen/jigsaw.cpp
  src/worldgen/generator.cpp
  src/phys/physics.cpp
  src/ai/path_type.cpp
  src/ai/path.cpp
  src/ai/walk_nodes.cpp
  src/ai/navigation.cpp
  src/ai/control.cpp
  src/ai/random_pos.cpp
  src/item/components.cpp
  src/item/codec.cpp
  src/item/stack.cpp
  src/item/recipes.cpp
  src/item/tool.cpp
  src/item/food.cpp
  src/item/combat.cpp
  src/entity/attributes.cpp
  src/entity/effects.cpp
  src/server/attributes.cpp
  src/server/damage.cpp
  src/server/combat.cpp
  src/server/mining.cpp
  src/server/eating.cpp
  src/server/experience.cpp
  src/server/projectiles.cpp
  src/server/ageable.cpp
  src/server/effects.cpp
  src/server/loot.cpp
  src/entity/store.cpp
  src/entity/tracker.cpp
  src/server/prelogin.cpp
  src/server/block_entity.cpp
  src/server/import.cpp
  src/server/files.cpp
  src/server/player_data.cpp
  src/server/world_setup.cpp
  src/server/inventory.cpp
  src/server/clock.cpp
  src/server/command.cpp
  src/server/command_args.cpp
  src/server/console.cpp
  src/server/hub.cpp
  src/server/mail.cpp
)
target_link_libraries(core
  PUBLIC mc_flags ${MC_SYSTEM_LIBS} Threads::Threads
  PRIVATE mc_core_flags pkg::DEFLATE pkg::YYJSON OpenSSL::Crypto ${MC_CRYPTO_LIBS} ${MC_HTTP_LIBS})
mc_needs_generated(core)
if(MC_SANITIZE)
  # World generation is arithmetic by the million a chunk. Unoptimized and under ASan a scenario that
  # joins a world of terrain held the cores for 26 s (the release build: 2 s), and five scenarios beside
  # it timed out. Optimized, the sanitizers still see every load and store of what places features.
  set_source_files_properties(
    src/worldgen/generator.cpp src/worldgen/region.cpp src/worldgen/feature.cpp src/worldgen/nether_feature.cpp src/worldgen/end_feature.cpp
    src/worldgen/jmath.cpp src/worldgen/tree.cpp src/worldgen/java_hash.cpp src/worldgen/cave.cpp src/worldgen/template.cpp
    src/worldgen/structure.cpp src/worldgen/starts.cpp src/worldgen/beard.cpp src/worldgen/pieces.cpp
    PROPERTIES COMPILE_OPTIONS "-O2")
  # Every server makes the table of every item's own components before it listens (item::load_defaults:
  # some twenty thousand tags through the NBT reader and the components' codecs). Unoptimized that was
  # 0.4 s of each of the two hundred servers the scenarios start on this build; so it is 0.15 s.
  set_source_files_properties(src/item/codec.cpp src/item/components.cpp src/nbt/nbt.cpp
    PROPERTIES COMPILE_OPTIONS "-O2")
  # The terrain itself - noise, density, biomes, aquifers, the surface, the carvers - is the larger part
  # by far (a chunk of features needs the terrain of 96): with the sanitizers a new world's first chunk
  # took 9 s where it takes 3 s without them on these seven files, and the scenarios of such worlds,
  # which run on this build too, held the cores for a minute each. These files read no input but the
  # seed and index nothing by it; they ran under both sanitizers until trees and caves were here.
  set_source_files_properties(
    src/worldgen/noise.cpp src/worldgen/density.cpp src/worldgen/climate.cpp src/worldgen/aquifer.cpp src/worldgen/terrain.cpp
    src/worldgen/material.cpp src/worldgen/carver.cpp
    PROPERTIES COMPILE_OPTIONS "-O2;-fno-sanitize=all")
endif()
if(MC_PCH)
  target_precompile_headers(core PRIVATE ${CMAKE_SOURCE_DIR}/src/server/game.hpp)
  get_target_property(mc_plain_sources core SOURCES)
  list(REMOVE_ITEM mc_plain_sources ${MC_GAME_SOURCES})
  set_source_files_properties(${mc_plain_sources} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

# Every executable on Windows carries the manifest: UTF-8 as the code page of the process, so that a path
# with letters outside the user's code page is a path - fopen's, std::filesystem's, yyjson's alike.
function(mc_executable target)
  if(WIN32)
    target_sources(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src/base/windows.rc)
  endif()
endfunction()

add_executable(server_exe src/main.cpp)
mc_executable(server_exe)
set_target_properties(server_exe PROPERTIES OUTPUT_NAME ${MC_EXE})
target_link_libraries(server_exe PRIVATE core mc_core_flags)
mc_needs_generated(server_exe)
mc_lto_cache(server_exe)

if(MC_TESTS)
  if(WIN32)  # the static one, as its .pc file describes it (the package's CMake files name the DLL)
    mc_pkg(GTEST_MAIN gtest_main)
    if(GTEST_MAIN_FOUND)
      set(GTest_FOUND TRUE)
      add_library(GTest::gtest_main ALIAS pkg::GTEST_MAIN)
    endif()
  else()
    find_package(GTest)
  endif()
  if(GTest_FOUND)
    enable_testing()
    add_executable(unit_tests
      tests/unit/varint_test.cpp
      tests/unit/wire_test.cpp
      tests/unit/nbt_test.cpp
      tests/unit/snbt_test.cpp
      tests/unit/text_test.cpp
      tests/unit/frame_test.cpp
      tests/unit/crypto_test.cpp
      tests/unit/spsc_test.cpp
      tests/unit/workers_test.cpp
      tests/unit/mail_test.cpp
      tests/unit/hub_test.cpp
      tests/unit/dimensions_test.cpp
      tests/unit/world_test.cpp
      tests/unit/store_test.cpp
      tests/unit/player_data_test.cpp
      tests/unit/ticks_test.cpp
      tests/unit/fluid_test.cpp
      tests/unit/redstone_test.cpp
      tests/unit/physics_test.cpp
      tests/unit/path_test.cpp
      tests/unit/walk_test.cpp
      tests/unit/enchanting_test.cpp
      tests/unit/mind_test.cpp
      tests/unit/brain_test.cpp
      tests/unit/light_test.cpp
      tests/unit/entity_test.cpp
      tests/unit/attributes_test.cpp
      tests/unit/damage_test.cpp
      tests/unit/item_test.cpp
      tests/unit/mining_test.cpp
      tests/unit/effects_test.cpp
      tests/unit/food_test.cpp
      tests/unit/experience_test.cpp
      tests/unit/sleep_test.cpp
      tests/unit/spawning_test.cpp
      tests/unit/combat_test.cpp
      tests/unit/loot_test.cpp
      tests/unit/chest_loot_test.cpp
      tests/unit/map_test.cpp
      tests/unit/inventory_test.cpp
      tests/unit/container_test.cpp
      tests/unit/command_test.cpp
      tests/unit/chat_test.cpp
      tests/unit/time_test.cpp
      tests/unit/weather_test.cpp
      tests/unit/worldgen_test.cpp
      tests/unit/region_test.cpp
      tests/unit/gen_pipeline_test.cpp
      tests/unit/feature_test.cpp
      tests/unit/structure_test.cpp
      tests/unit/thread_patches.cpp
    )
    target_link_libraries(unit_tests PRIVATE core GTest::gtest_main OpenSSL::Crypto)
    mc_executable(unit_tests)
    if(MC_PCH)
      target_precompile_headers(unit_tests PRIVATE <gtest/gtest.h>)  # a second of every test file
    endif()
    mc_needs_generated(unit_tests)
    mc_lto_cache(unit_tests)
    add_test(NAME unit COMMAND unit_tests)
    add_test(NAME integration
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/integration/run.py $<TARGET_FILE:server_exe> -j 0)
    set_tests_properties(integration PROPERTIES TIMEOUT 480)
    if(WIN32)  # (a process and a socket cost more there, and nothing is tuned)
      set_tests_properties(integration PROPERTIES TIMEOUT 1800)
    endif()
  else()
    message(WARNING "GoogleTest not found: unit tests are not built")
  endif()
endif()

# What tools/vanilla/terrain_probe.py asks the generator with. Built when the probe is run, not with `all`.
add_executable(terrain_dump EXCLUDE_FROM_ALL tools/vanilla/terrain_dump.cpp)
target_link_libraries(terrain_dump PRIVATE core mc_core_flags)
mc_executable(terrain_dump)
mc_needs_generated(terrain_dump)
mc_lto_cache(terrain_dump)

# ...and what tools/vanilla/feature_probe.py has decorate chunks in a vanilla server's order.
add_executable(feature_dump EXCLUDE_FROM_ALL tools/vanilla/feature_dump.cpp)
target_link_libraries(feature_dump PRIVATE core mc_core_flags)
mc_executable(feature_dump)
mc_needs_generated(feature_dump)
mc_lto_cache(feature_dump)

# ...and what tools/vanilla/structure_probe.py asks about a world's structures.
add_executable(structure_dump EXCLUDE_FROM_ALL tools/vanilla/structure_dump.cpp)
target_link_libraries(structure_dump PRIVATE core mc_core_flags)
mc_executable(structure_dump)
mc_needs_generated(structure_dump)
mc_lto_cache(structure_dump)

if(MC_BENCH)
  add_executable(bench bench/bench.cpp bench/world_bench.cpp bench/entity_bench.cpp bench/item_bench.cpp
    bench/nbt_bench.cpp bench/game_bench.cpp bench/command_bench.cpp bench/physics_bench.cpp bench/path_bench.cpp bench/mind_bench.cpp)
  target_link_libraries(bench PRIVATE core mc_core_flags OpenSSL::Crypto)
  mc_executable(bench)
  mc_needs_generated(bench)
  mc_lto_cache(bench)
endif()
