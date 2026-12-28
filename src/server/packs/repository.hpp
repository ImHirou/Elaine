// SPDX-License-Identifier: GPL-3.0-or-later
// Which data packs there are and which of them are on (PackRepository, FolderRepositorySource, ServerPacksSource,
// MinecraftServer.configurePackRepository, DataPackConfig) - docs/conventions/data-packs.md.
//
// What this server is made of is a pack like any other to a client: "vanilla", which cannot be switched off here, for its recipes
// and its loot are tables of the program. The three that hold a feature ("minecart_improvements"...) are there and refused, as in
// a vanilla world that was not made with them. One of them, "trade_rebalance", is nothing but files, and a world may be made with
// it
// (`initial-enabled-packs`), or come from vanilla with it.
//
// A Repository is made whole - by whoever opens the world, later by a worker - and never changed once it is handed on: the hub
// and every game have the same one (server/packs/keeper.hpp).
#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/pattern.hpp"
#include "text/text.hpp"

namespace server {

namespace cmd {
class Registry;
}

namespace packs {

struct Library;   // server/packs/library.hpp
class Resources;  // server/packs/resources.hpp

inline constexpr std::string_view kVanilla = "vanilla";  // what the program holds: server/packs/own.hpp has its files

// WorldDataConfiguration: what a world keeps of it - which are on, the lowest first, and which there were and were not
// (DataPackConfig); and which features it was made with (`enabled_features`), beyond "minecraft:vanilla", which each has.
struct Config {
    std::vector<std::string> enabled{std::string(kVanilla)}, disabled{}, features{};
    bool operator==(const Config&) const = default;
};

struct Pack {
    enum Source : u8 { kBuiltIn, kFeature, kWorld };  // PackSource
    std::string id;                                   // "vanilla", "file/my_pack.zip"
    Source source = kWorld;
    std::vector<u8> description;                  // a component's tag
    std::vector<std::string> features, overlays;  // (server/packs/metadata.hpp)
    std::string path;                             // where it lies: a folder, or an archive; of one that is built in nothing
    bool archive = false;
    // The world's own word of itself, laid beneath all others as if it were a pack (server/packs/made_with.hpp): its files,
    // "data/x/dimension/a.json". It is in no list of packs, and no filter takes anything of it. `spare`: it is what
    // `generator-settings` says of a world that is being made, which does without it where it cannot be read.
    std::vector<std::pair<std::string, std::string>> texts;
    bool spare = false;

    // The program has its files, and they are not its tables: a feature's (server/packs/own.hpp, feature_files).
    bool of_a_feature() const { return source == kFeature; }

    // Pack.getChatLink: "[my_pack (world)]" - green where it is on, red where not -, what it says of itself under the mouse, and
    // its name for the line that is being typed.
    text::Text link(bool enabled) const;
};

// There is nothing among them that lies in a world's folder, and no feature: what they hold is what the program does.
bool only_own(const std::vector<Pack>& packs);

struct Repository {
    std::vector<Pack> available;        // by id
    std::vector<std::string> selected;  // the lowest first: what stands behind lies over what stands before
    std::vector<std::string> features;  // the world's: Config::features

    const Pack* pack(std::string_view id) const;  // null: there is none
    bool on(std::string_view id) const;
    std::vector<Pack> those(const std::vector<std::string>& ids) const;  // of those that there are, in this order
    // MinecraftServer.getSelectedPacks(..., true): every other that there is is one that is off.
    Config config() const;
};

// Where a world's packs lie, and the file that says which links may be followed (LevelStorageSource.parseValidator); no folder: a
// world that is not kept, which has none but the built in.
struct Place {
    std::string folder;  // <world>/datapacks
    std::string links;   // allowed_symlinks.txt, beside the world's folder
    bool writes = true;  // elaine.json's saving.world: not so, and nothing is made in `folder`, nor the folder itself
};

// What a server is started with: made by the thread that opens the world, before any other is there (server/packs/start.hpp).
struct Opened {
    std::shared_ptr<const Repository> repository;  // null: nobody has looked (a test)
    std::shared_ptr<Resources> resources;  // all they hold, while the server starts; null once it has - and without a pack
    std::shared_ptr<const Library> library;
    Place place;
    u8 level = 2;                                // function-permission-level
    void (*commands)(cmd::Registry&) = nullptr;  // Game::fill_commands
    bool was_there = false;                      // the world has a file of its own already: there may be chunks of it
};

// PackRepository.discoverAvailable. What is no pack is named in the log. Reads the disk. `give_up`: Allowance's - which each pack
// has one of for being looked at -; where that is set these are not all there are.
std::vector<Pack> discover(const Place& place, const std::atomic<bool>* give_up = nullptr);

// PackRepository.reload: what there is is looked at again, and of what was on that which is still there stays.
void reload(Repository& all, const Place& place, const std::atomic<bool>* give_up = nullptr);

// configurePackRepository: which are on as a world is opened, of what it was kept with. One it has not seen is switched on, above
// the others. `safe`: vanilla's alone (`--safeMode`). `anew`: initMode, a world that is being made: it has the features that its
// packs ask for; any other has those it was made with, and the packs that hold them are on.
void configure(Repository& all, const Config& kept, bool safe, bool anew = false);

// ReloadCommand.discoverNewPacks: those that are on, and above them those that the world has never seen.
std::vector<std::string> with_new(const Repository& all, const Config& kept);

// StringArgumentType.escapeIfRequired: a name as it is typed where a string is read, in quotes if it has to be.
std::string as_typed(std::string_view name);

// PathAllowList: which links may stand in a pack, by what they point at. A line for each: what the target begins with, or [glob]
// or [regex] and a pattern of the whole of it. (With a mistake in one no link is allowed.)
class AllowedLinks {
  public:
    static bool parse(std::string_view text, AllowedLinks& out, std::string& why);
    bool allows(std::string_view target, Allowance& may) const;

  private:
    std::vector<std::string> prefixes_;
    std::vector<Pattern> patterns_;
};

}  // namespace packs
}  // namespace server
