// SPDX-License-Identifier: GPL-3.0-or-later
// What a world is made with, beside its seed: which dimensions it has, and what each is (WorldGenSettings' `dimensions`;
// WorldKept::made_with). A new world has them of the preset that `level-type` names, one that is taken over from vanilla of its
// own file, and one that is there of its world.json. **What the world is made of is said here and nowhere else**: whoever makes
// it (save/world_setup.cpp) does not look at `level-type` again.
//
// A data pack's `dimension/` is ahead of all of it (WorldDimensions.bake), and it is read as those files are: laid beneath the
// packs as if it were one of them (over_the_worlds_own; read/dimensions.cpp). What was read there of a world that is new is what
// the world keeps (settle).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "server/packs/repository.hpp"

struct yyjson_val;

namespace server {

struct Settings;
struct WorldInfo;
struct WorldKept;

namespace packs {

// What stands in the place of a stem, as world.json has it: the overworld is what this server says in its own words
// (`generator` in world.json: WorldInfo::flat, noise); and: there is no such level, which only the nether and the end may be.
inline constexpr std::string_view kTheWorldsGenerator = "\"generator\"", kNoLevel = "null";
inline bool is_stem(std::string_view said) { return said.starts_with('{'); }

// world.json's `dimensions`: "x:moon": {"type": ..., "generator": {...}}. An overworld is among them, whatever it is (`third`: in
// kWorldFormatThird one that is not named is this server's own). False: it is not what this server writes.
bool made_with_of(yyjson_val* said, bool third, WorldKept& out);

// DedicatedServerProperties.WorldDimensionData.create, of a world that is new: the dimensions of the preset that `level-type`
// names, a pack's or the jar's, but for those that are as the jar's `normal` has them: these this server says in its own words,
// and so it does the jar's `flat` (WorldInfo::begins_flat). `settings`: the overworld as `generator-settings` has it, where that
// is asked. `packs`: null: none is on. False, with `err`.
bool make_with_level_type(const Settings& s, const Resources* packs, WorldInfo& world, std::string& settings, std::string& err);

// ...of a vanilla world that is to be taken over: `data` of its world_gen_settings.dat. All that it has, but for the three
// dimensions of the game where noise makes them: those end where they have been explored, so far (WorldInfo::noise,
// nether_and_end). False, with `why`: something of it cannot be written down.
bool take_over(nbt::Tag data, WorldKept& out, std::string& why);

// The packs with what the world is made with beneath them, which is called so in the log; and above that `settings`, if there
// are any.
inline constexpr std::string_view kOfWorldJson = "the world itself (world.json: dimensions)",
                                  kOfVanillas = "the world itself (data/minecraft/world_gen_settings.dat)";
std::vector<Pack> over_the_worlds_own(const WorldKept& kept, std::vector<Pack> packs, std::string_view name,
                                      const std::string& settings = {});

// A new world has been read (Once::made_with): it keeps what came of that. One that has nothing but what this server says in its
// own words keeps nothing.
void settle(WorldInfo& world);

}  // namespace packs
}  // namespace server
