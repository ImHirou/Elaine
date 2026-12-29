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
option(MC_UNITY "Compile the files of the game some at a time where their names allow it: less to build from nothing" ON)
set(MC_UNITY_FILES "6" CACHE STRING "With MC_UNITY: the most files that are compiled as one")
set(MC_LTO_CACHE_ENTRIES "1200" CACHE STRING
    "With MC_LTO_CACHE: how many partitions are kept for each binary (a link of the server makes 566, 2026-12-29)")
option(MC_TESTS "Build unit tests" ON)
option(MC_BENCH "Build micro-benchmarks" ON)
option(MC_FRAME_POINTERS "Keep frame pointers (cheap, makes perf call graphs reliable)" OFF)
set(MC_SANITIZE "" CACHE STRING "Sanitizers for dev builds, e.g. address,undefined")
option(MC_SANITIZE_WORLDGEN "With MC_SANITIZE: the terrain's arithmetic too, which is slow and left out else" OFF)
option(MC_SANITIZE_TRAP "With MC_SANITIZE: a null pointer, a misaligned one, one past its object is a trap - place and stack, no words" ON)
set(MC_SANITIZE_OPT "1" CACHE STRING "With MC_SANITIZE: the -O level; 0 for a debugger")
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
  # -O1: every scenario runs on this build, and at -O0 it was seven eighths of what they cost. (The compiler does a third more
  # for it - 47 to 36 thousand million instructions, three files of the game -, and two thirds more again for -O2.)
  target_compile_options(mc_flags INTERFACE
    -fsanitize=${MC_SANITIZE} -fno-sanitize=vptr -fno-omit-frame-pointer -g${MC_DEBUG_LEVEL} -O${MC_SANITIZE_OPT})
  target_link_options(mc_flags INTERFACE -fsanitize=${MC_SANITIZE})
  if(MC_SANITIZE_TRAP AND MC_SANITIZE MATCHES "undefined" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # UBSan's words need a record of every place where it looks, in writable memory, which ASan then guards one by one: a million
    # of them were 158 MB of the server, relocated by the loader at every start, registered one after the other, and read
    # through for leaks at every end - and a quarter of the compiler's work at -O1. Nearly all are of the checks that are made
    # wherever a pointer is followed, and what those say is the place. So they are traps: they find the same, and ASan says "ILL"
    # with the stack, line and column. What is about a number - an overflow, a shift, an index, a bool that is none - keeps its
    # words. (-DMC_SANITIZE_TRAP=OFF: words for all of it.) With -O1 and the fixed address below: 0.70 -> 0.28 s of a core for a
    # server that starts and stops, 463 -> 113 MB of binary, and the most memory a scenario's server had 585 -> 244 MB.
    target_compile_options(mc_flags INTERFACE
      -fsanitize-trap=null,alignment,object-size,pointer-overflow,nonnull-attribute,returns-nonnull-attribute)
  endif()
  if(MC_SANITIZE MATCHES "address")  # at a fixed address: nothing for the loader to relocate, and what is not written stays the file's
    target_compile_options(mc_flags INTERFACE -fno-pie)
    target_link_options(mc_flags INTERFACE -no-pie)
  endif()
endif()
target_include_directories(mc_flags INTERFACE ${CMAKE_SOURCE_DIR}/src)

# Server code is built without exceptions and RTTI (smaller, faster; nothing unwinds
# through a frame of ours). Tests keep the defaults because GoogleTest wants them.
add_library(mc_core_flags INTERFACE)
target_compile_options(mc_core_flags INTERFACE -fno-exceptions -fno-rtti)

if(MC_LTO AND NOT MC_SANITIZE AND CMAKE_BUILD_TYPE MATCHES "Release|RelWithDebInfo")
  include(CheckIPOSupported)
  check_ipo_supported(RESULT mc_ipo OUTPUT mc_ipo_msg)
  if(mc_ipo)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    # One link at a time: each takes every thread there is. The server's and the unit tests' side by side were 324 and 641 s on
    # four cores and went into swap; the server's alone is 186 (2026-12-29, nothing kept from the last).
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS mc_lto_link=1)
    set(CMAKE_JOB_POOL_LINK mc_lto_link)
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
    target_link_options(${target} PRIVATE -flto-incremental=${dir} -flto-incremental-cache-size=${MC_LTO_CACHE_ENTRIES})
  endif()
endfunction()

# mc_fast_link(<target>): with LLVM's linker, if it is there, what is no LTO link - a second where binutils' takes four. (GCC's LTO
# needs a linker that knows its plugin, which that one does not.)
find_program(MC_LLD NAMES ld.lld)
function(mc_fast_link target)
  if(MC_LLD AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_link_options(${target} PRIVATE -fuse-ld=lld)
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
  set(MC_PLATFORM_SOURCES src/base/platform_win.cpp src/base/platform_sockets_win.cpp src/server/login/session_auth_winhttp.cpp)
else()
  mc_pkg(URING liburing>=2.4 REQUIRED)
  find_package(CURL REQUIRED)
  set(MC_SYSTEM_LIBS pkg::URING)
  set(MC_HTTP_LIBS CURL::libcurl)
  set(MC_PLATFORM_SOURCES src/base/platform_linux.cpp src/base/platform_sockets_linux.cpp src/server/login/session_auth_curl.cpp)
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
# mc_who_includes(<out> <header> <file>...): those of the files that reach the header, by themselves or through another.
function(mc_who_includes out header)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/cmake/who_includes.py ${header} ${ARGN}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE found OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  string(REPLACE "\n" ";" found "${found}")
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

# The files of the game itself, each of which includes server/game.hpp: five seconds of parsing (the
# standard library, the generated tables, every part of the game's state) that MC_PCH makes once, as a
# precompiled header. Whoever includes it and is not listed here gets it all the same (below: twenty-six
# files stood in the core's own list, and were 7 s each where they are 2 s).
# The other files of the core compile without it, as they would without the option.
set(MC_GAME_SOURCES
  src/server/blocks/block_actions.cpp
  src/server/blocks/block_entities.cpp
  src/server/blocks/block_shapes.cpp
  src/server/blocks/openables.cpp
  src/server/redstone/signals.cpp
  src/server/redstone/wire.cpp
  src/server/redstone/diodes.cpp
  src/server/redstone/switches.cpp
  src/server/blocks/shelves.cpp
  src/server/blocks/stations.cpp
  src/server/blocks/bookshelves.cpp
  src/server/blocks/ender_chests.cpp
  src/server/blocks/jukeboxes.cpp
  src/server/blocks/campfires.cpp
  src/server/blocks/brewing.cpp
  src/server/blocks/lecterns.cpp
  src/server/blocks/shulker_boxes.cpp
  src/server/blocks/speleothems.cpp
  src/server/blocks/geysers.cpp
  src/server/blocks/bells.cpp
  src/server/blocks/game_master.cpp
  src/server/blocks/beacons.cpp
  src/server/blocks/vaults.cpp
  src/server/blocks/enchanting.cpp
  src/server/blocks/hives.cpp
  src/server/blocks/command_blocks.cpp
  src/server/blocks/cauldrons.cpp
  src/server/blocks/anvil.cpp
  src/server/blocks/brushing.cpp
  src/server/blocks/statues.cpp
  src/server/blocks/fire.cpp
  src/server/blocks/sculk.cpp
  src/server/blocks/sculk_sensors.cpp
  src/server/blocks/sculk_shriekers.cpp
  src/server/blocks/dripleaf.cpp
  src/server/blocks/decorated_pots.cpp
  src/server/redstone/detectors.cpp
  src/server/redstone/pistons.cpp
  src/server/redstone/rails.cpp
  src/server/redstone/hoppers.cpp
  src/server/redstone/dispensers.cpp
  src/server/redstone/dispense_items.cpp
  src/server/blocks/double_plants.cpp
  src/server/blocks/crops.cpp
  src/server/blocks/attached.cpp
  src/server/blocks/candles.cpp
  src/server/blocks/clicked.cpp
  src/server/blocks/growers.cpp
  src/server/blocks/conduits.cpp
  src/server/blocks/ice.cpp
  src/server/blocks/water_plants.cpp
  src/server/blocks/trees.cpp
  src/server/structures.cpp
  src/server/templates.cpp
  src/server/loaded_template.cpp
  src/server/tests/registry.cpp
  src/server/tests/plan.cpp
  src/server/tests/instance.cpp
  src/server/tests/runner.cpp
  src/server/blocks/bone_meal.cpp
  src/server/blocks/pots.cpp
  src/server/blocks/golems.cpp
  src/server/blocks/heads.cpp
  src/server/blocks/eggs.cpp
  src/server/blocks/beds.cpp
  src/server/blocks/block_updates.cpp
  src/server/boss_bars.cpp
  src/server/chat.cpp
  src/server/chat_session.cpp
  src/server/chunks.cpp
  src/server/commands/commands.cpp
  src/server/commands/bossbar.cpp
  src/server/commands/scoreboard.cpp
  src/server/commands/team.cpp
  src/server/save/entity_tags.cpp
  src/server/end/crystals.cpp
  src/server/end/dragon.cpp
  src/server/end/dragon_phases.cpp
  src/server/end/fight.cpp
  src/server/end/gateways.cpp
  src/server/entities/clouds.cpp
  src/server/entities/item_spawners.cpp
  src/server/entities/potions.cpp
  src/server/items/bottles.cpp
  src/server/save/particle_tags.cpp
  src/server/entities/explosion.cpp
  src/server/items/buckets.cpp
  src/server/items/bundles.cpp
  src/server/items/books.cpp
  src/server/items/held_up.cpp
  src/server/items/compasses.cpp
  src/server/items/debug_stick.cpp
  src/server/blocks/falling.cpp
  src/server/blocks/fluids.cpp
  src/server/game.cpp
  src/server/game_events.cpp
  src/server/game_rules.cpp
  src/server/vibrations.cpp
  src/server/travel.cpp
  src/server/portals.cpp
  src/server/commands/errands.cpp
  src/server/blocks/portal_blocks.cpp
  src/server/items/inventory_actions.cpp
  src/server/items/mob_buckets.cpp
  src/server/entities/item_entities.cpp
  src/server/save/persist.cpp
  src/server/entities/physics.cpp
  src/server/entities/steps.cpp
  src/server/entities/hanging.cpp
  src/server/entities/cushions.cpp
  src/server/entities/armor_stands.cpp
  src/server/mobs/mobs.cpp
  src/server/mobs/equipment.cpp
  src/server/mobs/pickup.cpp
  src/server/mobs/goals_idle.cpp
  src/server/mobs/flying.cpp
  src/server/mobs/goals_animals.cpp
  src/server/mobs/goals_attack.cpp
  src/server/mobs/goals_target.cpp
  src/server/mobs/goals_blocks.cpp
  src/server/mobs/mob_animals.cpp
  src/server/mobs/mob_armadillo.cpp
  src/server/mobs/mob_blaze.cpp
  src/server/mobs/mob_enderman.cpp
  src/server/mobs/mob_goat.cpp
  src/server/mobs/mob_hoglins.cpp
  src/server/mobs/brains.cpp
  src/server/mobs/behaviors_core.cpp
  src/server/mobs/behaviors_fight.cpp
  src/server/mobs/behaviors_away.cpp
  src/server/mobs/behaviors_jump.cpp
  src/server/mobs/behaviors_shared.cpp
  src/server/mobs/behaviors_water.cpp
  src/server/mobs/mob_frog.cpp
  src/server/mobs/mob_creaking.cpp
  src/server/mobs/mob_monsters.cpp
  src/server/mobs/mob_mites.cpp
  src/server/mobs/jockeys.cpp
  src/server/mobs/put_on_others.cpp
  src/server/mobs/reinforcements.cpp
  src/server/mobs/shearing.cpp
  src/server/mobs/mob_shulker.cpp
  src/server/mobs/mob_sniffer.cpp
  src/server/mobs/mob_snow_golem.cpp
  src/server/mobs/mob_iron_golem.cpp
  src/server/mobs/mob_zombified_piglin.cpp
  src/server/mobs/mob_zombie_villager.cpp
  src/server/mobs/mob_polar_bear.cpp
  src/server/mobs/goals_doors.cpp
  src/server/mobs/mob_vindicator.cpp
  src/server/mobs/mob_camel.cpp
  src/server/mobs/mob_strider.cpp
  src/server/mobs/mob_horse.cpp
  src/server/mobs/mob_llama.cpp
  src/server/mobs/merchants.cpp
  src/server/mobs/mounts.cpp
  src/server/mobs/interact.cpp
  src/server/players.cpp
  src/server/save/saved_tags.cpp
  src/server/blocks/signs.cpp
  src/server/items/spawn_eggs.cpp
  src/server/mobs/spawn_rules.cpp
  src/server/blocks/spawners.cpp
  src/server/blocks/spawn_data.cpp
  src/server/blocks/trial_config.cpp
  src/server/blocks/trial_spawners.cpp
  src/server/blocks/creaking_hearts.cpp
  src/server/mobs/spawning.cpp
  src/server/mobs/structure_mobs.cpp
  src/server/items/transformers.cpp
  src/server/time.cpp
  src/server/weather.cpp
  src/server/world_border.cpp
  src/server/locator.cpp
  src/server/commands/locate.cpp
  src/server/items/maps.cpp
  src/server/items/map_frames.cpp
  src/server/items/merchant_menu.cpp
  src/server/items/trade_stock.cpp
  src/server/items/trades.cpp
)
# The mobs of a family have a file or two each (docs/conventions/mob-ai.md, "A class's hooks"): whatever is there is built, and
# is not entered here.
# So are the files of what is kept of what players did (docs/conventions/records.md), the commands' and the data packs'.
file(GLOB mc_mob_sources RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS src/server/mobs/*.cpp src/server/records/*.cpp
  src/server/commands/*.cpp src/server/packs/*.cpp src/server/packs/read/*.cpp)
list(REMOVE_ITEM mc_mob_sources src/server/mobs/ageable.cpp src/server/commands/command.cpp src/server/commands/command_args.cpp
  src/server/commands/access.cpp)
list(APPEND MC_GAME_SOURCES ${mc_mob_sources})
list(REMOVE_DUPLICATES MC_GAME_SOURCES)
add_library(core STATIC
  ${MC_GAME_SOURCES}
  src/base/log.cpp
  src/base/java_number.cpp
  src/base/workers.cpp
  src/base/live.cpp
  ${MC_PLATFORM_SOURCES}
  src/proto/wire.cpp
  src/proto/frame.cpp
  src/proto/static_data.cpp
  src/proto/registries.cpp
  src/proto/live.cpp
  src/proto/tags.cpp
  src/nbt/nbt.cpp
  src/nbt/snbt.cpp
  src/nbt/ops.cpp
  src/nbt/edit.cpp
  src/nbt/tree.cpp
  src/nbt/upgrade/upgrade.cpp
  src/nbt/upgrade/tags.cpp
  src/nbt/upgrade/json.cpp
  src/nbt/upgrade/schema.cpp
  src/nbt/upgrade/steps.cpp
  src/nbt/upgrade/steps_names.cpp
  src/nbt/upgrade/steps_entities.cpp
  src/nbt/upgrade/steps_block_entities.cpp
  src/nbt/upgrade/steps_items.cpp
  src/nbt/upgrade/steps_components.cpp
  src/nbt/upgrade/steps_texts.cpp
  src/nbt/upgrade/uri.cpp
  src/text/component.cpp
  src/text/text.cpp
  src/text/nbt_text.cpp
  src/crypto/cfb8.cpp
  src/crypto/auth.cpp
  src/crypto/rsa.cpp
  src/net/rcon.cpp
  src/crypto/hmac.cpp
  src/crypto/session_keys.cpp
  src/net/reactor.cpp
  src/server/settings.cpp
  src/server/options.cpp
  src/server/waypoints.cpp
  src/server/login/session_auth.cpp
  src/server/login/services_keys.cpp
  src/world/block.cpp
  src/world/older.cpp
  src/world/section.cpp
  src/world/light.cpp
  src/world/light_alone.cpp
  src/world/chunk.cpp
  src/world/biomes.cpp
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
  src/world/poi.cpp
  src/worldgen/random.cpp
  src/worldgen/noise.cpp
  src/worldgen/normal_noise.cpp
  src/worldgen/density.cpp
  src/worldgen/bounds.cpp
  src/worldgen/budget.cpp
  src/worldgen/cost.cpp
  src/worldgen/interval.cpp
  src/worldgen/functions.cpp
  src/worldgen/compile.cpp
  src/worldgen/cells.cpp
  src/worldgen/climate.cpp
  src/worldgen/climate_tree.cpp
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
  src/worldgen/place.cpp
  src/worldgen/mobs.cpp
  src/worldgen/spawn_boxes.cpp
  src/worldgen/mineshaft.cpp
  src/worldgen/stronghold.cpp
  src/worldgen/fortress.cpp
  src/worldgen/monument.cpp
  src/worldgen/mansion.cpp
  src/worldgen/end_city.cpp
  src/worldgen/template_pieces.cpp
  src/worldgen/jigsaw.cpp
  src/worldgen/biomes.cpp
  src/worldgen/generation.cpp
  src/worldgen/generator.cpp
  src/phys/minecart.cpp
  src/phys/physics.cpp
  src/phys/boat.cpp
  src/phys/dragon.cpp
  src/phys/riding.cpp
  src/ai/path_type.cpp
  src/ai/path.cpp
  src/ai/swim_nodes.cpp
  src/ai/walk_nodes.cpp
  src/ai/fly_nodes.cpp
  src/ai/navigation.cpp
  src/ai/control.cpp
  src/ai/random_pos.cpp
  src/ai/dragon_nodes.cpp
  src/item/components.cpp
  src/item/bundle.cpp
  src/item/codec.cpp
  src/item/dialog.cpp
  src/item/patched.cpp
  src/item/stack.cpp
  src/item/using.cpp
  src/item/recipes.cpp
  src/item/recipe_tables.cpp
  src/item/tool.cpp
  src/item/food.cpp
  src/item/equippable.cpp
  src/item/dispense_behavior.cpp
  src/item/combat.cpp
  src/item/ammo.cpp
  src/item/trading.cpp
  src/item/slot_range.cpp
  src/entity/attributes.cpp
  src/entity/effects.cpp
  src/server/entities/attributes.cpp
  src/server/entities/damage.cpp
  src/server/entities/combat.cpp
  src/server/blocks/mining.cpp
  src/server/items/eating.cpp
  src/server/items/ranged_weapons.cpp
  src/server/entities/experience.cpp
  src/server/entities/projectiles.cpp
  src/server/entities/fireworks.cpp
  src/server/entities/leashes.cpp
  src/server/entities/tridents.cpp
  src/server/entities/boots.cpp
  src/server/entities/enchantment_effects.cpp
  src/server/entities/wind_charges.cpp
  src/server/entities/ender_eyes.cpp
  src/server/entities/fishing.cpp
  src/server/lightning.cpp
  src/server/precipitation.cpp
  src/server/riding.cpp
  src/server/entities/vehicles.cpp
  src/server/entities/boats.cpp
  src/server/entities/minecarts.cpp
  src/server/mobs/ageable.cpp
  src/server/entities/effects.cpp
  src/server/items/loot.cpp
  src/server/items/item_modifier.cpp
  src/server/items/slot_source.cpp
  src/server/items/predicates.cpp
  src/server/items/loot_numbers.cpp
  src/server/items/loot_validation.cpp
  src/server/items/loot_conditions.cpp
  src/server/items/loot_table.cpp
  src/server/items/loot_level.cpp
  src/server/items/jar_loot.cpp
  src/server/items/slots.cpp
  src/entity/store.cpp
  src/entity/purses.cpp
  src/entity/riding.cpp
  src/entity/tracker.cpp
  src/entity/variants.cpp
  src/server/login/prelogin.cpp
  src/server/login/forwarding.cpp
  src/server/login/intent.cpp
  src/server/blocks/block_entity.cpp
  src/server/save/import.cpp
  src/server/save/import_structures.cpp
  src/server/save/files.cpp
  src/server/save/player_data.cpp
  src/server/save/world_setup.cpp
  src/server/items/inventory.cpp
  src/server/clock.cpp
  src/server/dimensions.cpp
  src/server/commands/command.cpp
  src/server/commands/command_args.cpp
  src/server/console.cpp
  src/server/remote_console.cpp
  src/server/access.cpp
  src/server/names.cpp
  src/server/profile.cpp
  src/server/profiles.cpp
  src/server/commands/access.cpp
  src/server/hub.cpp
  src/server/custom_bars.cpp
  src/server/floor.cpp
  src/server/mail.cpp
)
target_link_libraries(core
  PUBLIC mc_flags ${MC_SYSTEM_LIBS} Threads::Threads
  PRIVATE mc_core_flags pkg::DEFLATE pkg::YYJSON OpenSSL::Crypto ${MC_CRYPTO_LIBS} ${MC_HTTP_LIBS})
mc_needs_generated(core)
# The file of what the server can leave out (server/options.hpp) is called after it.
set_source_files_properties(src/server/options.cpp PROPERTIES COMPILE_DEFINITIONS "MC_OPTIONS_FILE=\"${MC_EXE}.json\"")
if(MC_SANITIZE)
  # World generation is arithmetic by the million a chunk. Unoptimized and under ASan a scenario that
  # joins a world of terrain held the cores for 26 s (the release build: 2 s), and five scenarios beside
  # it timed out. Optimized, the sanitizers still see every load and store of what places features.
  set_source_files_properties(
    src/worldgen/generator.cpp src/worldgen/region.cpp src/worldgen/feature.cpp src/worldgen/nether_feature.cpp src/worldgen/end_feature.cpp
    src/worldgen/jmath.cpp src/worldgen/tree.cpp src/worldgen/java_hash.cpp src/worldgen/cave.cpp src/worldgen/template.cpp
    src/worldgen/structure.cpp src/worldgen/starts.cpp src/worldgen/beard.cpp src/worldgen/pieces.cpp src/worldgen/biomes.cpp
    PROPERTIES COMPILE_OPTIONS "-O2")
  # Tags and components: what every server reads as it starts, and every scenario hands about.
  set_source_files_properties(src/item/codec.cpp src/item/components.cpp src/nbt/nbt.cpp
    PROPERTIES COMPILE_OPTIONS "-O2")
  # The terrain itself - noise, density, biomes, aquifers, the surface, the carvers - is the larger part
  # by far (a chunk of features needs the terrain of 96): with the sanitizers a new world's first chunk
  # took 9 s where it takes 3 s without them on these files, and the scenarios of such worlds, which run
  # on this build too, held the cores for a minute each. So the build everybody runs leaves them out -
  # and what it says of them is nothing: they read no input but the seed, but they are vectors, tables
  # and buffers indexed by hand like any other. Whoever changes one of them builds once with
  # -DMC_SANITIZE_WORLDGEN=ON, and runs the unit tests of world generation on that (docs/testing.md).
  set(mc_terrain_options "-O2")
  if(NOT MC_SANITIZE_WORLDGEN)
    list(APPEND mc_terrain_options "-fno-sanitize=all")
  endif()
  set_source_files_properties(
    src/worldgen/noise.cpp src/worldgen/density.cpp src/worldgen/cells.cpp src/worldgen/climate.cpp src/worldgen/aquifer.cpp
    src/worldgen/terrain.cpp
    src/worldgen/material.cpp src/worldgen/carver.cpp
    PROPERTIES COMPILE_OPTIONS "${mc_terrain_options}")
endif()
if(MC_PCH)
  target_precompile_headers(core PRIVATE ${CMAKE_SOURCE_DIR}/src/server/game.hpp)
  get_target_property(mc_plain_sources core SOURCES)
  list(REMOVE_ITEM mc_plain_sources ${MC_GAME_SOURCES})
  mc_who_includes(mc_game_too server/game.hpp ${mc_plain_sources})
  list(REMOVE_ITEM mc_plain_sources ${mc_game_too})
  set_source_files_properties(${mc_plain_sources} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  # What the precompiled header does not save: GCC instantiates its templates again in every file, two seconds of the three that a
  # file of the game takes. Files compiled as one do it once; cmake/unity_groups.py says which may be.
  if(MC_UNITY)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/cmake/unity_groups.py ${MC_UNITY_FILES} ${MC_GAME_SOURCES} ${mc_game_too}
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE mc_groups OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    string(REPLACE "\n" ";" mc_groups "${mc_groups}")
    foreach(line IN LISTS mc_groups)
      string(REPLACE " " ";" line "${line}")
      list(GET line 0 mc_group)
      list(GET line 1 mc_file)
      set_source_files_properties(${mc_file} PROPERTIES UNITY_GROUP ${mc_group})
    endforeach()
    set_target_properties(core PROPERTIES UNITY_BUILD ON UNITY_BUILD_MODE GROUP)
  endif()
endif()

# Every executable on Windows carries the manifest: UTF-8 as the code page of the process, so that a path
# with letters outside the user's code page is a path - fopen's, std::filesystem's, yyjson's alike.
function(mc_executable target)
  if(WIN32)
    target_sources(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src/base/windows.rc)
  endif()
  if(MC_SANITIZE)
    target_sources(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src/base/sanitizers.cpp)  # (what they do at what they find)
  endif()
endfunction()

add_executable(server_exe src/main.cpp)
mc_executable(server_exe)
set_target_properties(server_exe PROPERTIES OUTPUT_NAME ${MC_EXE})
# What the server calls itself: this name and `project`'s version, to which main.cpp adds Minecraft's (docs/versioning.md).
set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS
  "MC_SERVER_NAME=\"${MC_EXE}\";MC_SERVER_VERSION=\"${PROJECT_VERSION}\"")
target_link_libraries(server_exe PRIVATE core mc_core_flags)
mc_needs_generated(server_exe)
mc_lto_cache(server_exe)
if(NOT CMAKE_INTERPROCEDURAL_OPTIMIZATION)
  mc_fast_link(server_exe)
endif()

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
    # (The unit tests of a family of mobs: whatever is there - docs/testing.md, "Where a scenario goes".)
    file(GLOB mc_mob_tests RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS tests/unit/mobs/*.cpp tests/unit/records/*.cpp
      tests/unit/commands/*.cpp tests/unit/packs/*.cpp)
    add_executable(unit_tests
      tests/unit/varint_test.cpp
      tests/unit/wire_test.cpp
      tests/unit/nbt_test.cpp
      tests/unit/snbt_test.cpp
      tests/unit/text_test.cpp
      tests/unit/frame_test.cpp
      tests/unit/crypto_test.cpp
      tests/unit/login_test.cpp
      tests/unit/spsc_test.cpp
      tests/unit/workers_test.cpp
      tests/unit/platform_test.cpp
      tests/unit/remote_console_test.cpp
      tests/unit/options_test.cpp
      tests/unit/properties_test.cpp
      tests/unit/proxy_test.cpp
      tests/unit/mail_test.cpp
      tests/unit/hub_test.cpp
      tests/unit/import_beneath_test.cpp
      tests/unit/reactor_cipher_test.cpp
      tests/unit/reactor_wake_test.cpp
      tests/unit/dimensions_test.cpp
      tests/unit/dims_test.cpp
      tests/unit/bars_test.cpp
      tests/unit/world_test.cpp
      tests/unit/older_test.cpp
      tests/unit/older_cells_test.cpp
      tests/unit/older_files_test.cpp
      tests/unit/unread_test.cpp
      tests/unit/store_test.cpp
      tests/unit/poi_test.cpp
      tests/unit/player_data_test.cpp
      tests/unit/ticks_test.cpp
      tests/unit/fluid_test.cpp
      tests/unit/redstone_test.cpp
      tests/unit/minecart_test.cpp
      tests/unit/physics_test.cpp
      tests/unit/live_test.cpp
      tests/unit/boat_test.cpp
      tests/unit/steps_test.cpp
      tests/unit/riding_test.cpp
      tests/unit/path_test.cpp
      tests/unit/walk_test.cpp
      tests/unit/moves_test.cpp
      tests/unit/amphibious_test.cpp
      tests/unit/swim_test.cpp
      tests/unit/fly_test.cpp
      tests/unit/creaking_test.cpp
      tests/unit/frog_test.cpp
      tests/unit/enchanting_test.cpp
      tests/unit/mind_test.cpp
      tests/unit/leash_test.cpp
      tests/unit/tame_test.cpp
      tests/unit/brain_test.cpp
      tests/unit/goat_test.cpp
      tests/unit/dragon_test.cpp
      tests/unit/hanging_test.cpp
      tests/unit/light_test.cpp
      tests/unit/tall_test.cpp
      tests/unit/listeners_test.cpp
      tests/unit/entity_test.cpp
      tests/unit/purses_test.cpp
      tests/unit/identity_test.cpp
      tests/unit/attributes_test.cpp
      tests/unit/damage_test.cpp
      tests/unit/item_test.cpp
      tests/unit/mining_test.cpp
      tests/unit/effects_test.cpp
      tests/unit/food_test.cpp
      tests/unit/dispense_behavior_test.cpp
      tests/unit/patched_test.cpp
      tests/unit/kept_tags_test.cpp
      tests/unit/clouds_test.cpp
      tests/unit/bucketed_test.cpp
      tests/unit/trial_test.cpp
      tests/unit/ender_eye_test.cpp
      tests/unit/experience_test.cpp
      tests/unit/fishing_test.cpp
      tests/unit/sleep_test.cpp
      tests/unit/raids_test.cpp
      tests/unit/spawning_test.cpp
      tests/unit/mount_test.cpp
      tests/unit/combat_test.cpp
      tests/unit/loot_test.cpp
      tests/unit/pickup_test.cpp
      tests/unit/jockeys_test.cpp
      tests/unit/horse_test.cpp
      tests/unit/chest_loot_test.cpp
      tests/unit/map_test.cpp
      tests/unit/bundle_test.cpp
      tests/unit/gathered_test.cpp
      tests/unit/inventory_test.cpp
      tests/unit/container_test.cpp
      tests/unit/command_test.cpp
      tests/unit/item_command_test.cpp
      tests/unit/chat_test.cpp
      tests/unit/time_test.cpp
      tests/unit/weather_test.cpp
      tests/unit/border_test.cpp
      tests/unit/worldgen_test.cpp
      tests/unit/worldgen_ways_test.cpp
      tests/unit/worldgen_rows_test.cpp
      tests/unit/biomes_test.cpp
      tests/unit/region_test.cpp
      tests/unit/gen_pipeline_test.cpp
      tests/unit/feature_test.cpp
      tests/unit/block_rules_test.cpp
      tests/unit/end_test.cpp
      tests/unit/structure_test.cpp
      tests/unit/structure_mobs_test.cpp
      tests/unit/spawn_boxes_test.cpp
      tests/unit/thread_patches.cpp
      ${mc_mob_tests}
    )
    target_link_libraries(unit_tests PRIVATE core GTest::gtest_main OpenSSL::Crypto)
    mc_executable(unit_tests)
    if(MC_PCH)
      target_precompile_headers(unit_tests PRIVATE <gtest/gtest.h>)  # a second of every test file
    endif()
    # (A class of these derives from one of the server's with functions of its own in a .cpp: that is built without RTTI, and there
    # is no type information of it to point to.)
    set_source_files_properties(tests/unit/item_command_test.cpp tests/unit/commands/loot_test.cpp  # (loot_world.hpp)
      tests/unit/packs/advancements_test.cpp tests/unit/packs/trades_test.cpp tests/unit/packs/providers_test.cpp
      tests/unit/packs/enchantment_effects_test.cpp
      PROPERTIES COMPILE_OPTIONS -fno-rtti SKIP_PRECOMPILE_HEADERS ON)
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
  add_executable(bench bench/bench.cpp bench/net_bench.cpp bench/world_bench.cpp bench/entity_bench.cpp bench/item_bench.cpp
    bench/nbt_bench.cpp bench/game_bench.cpp bench/command_bench.cpp bench/physics_bench.cpp bench/path_bench.cpp bench/mind_bench.cpp
    bench/gen_bench.cpp bench/chat_bench.cpp bench/waypoints_bench.cpp)
  target_link_libraries(bench PRIVATE core mc_core_flags OpenSSL::Crypto)
  mc_executable(bench)
  mc_needs_generated(bench)
  mc_lto_cache(bench)
endif()
