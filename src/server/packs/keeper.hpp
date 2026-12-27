// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs of a server that runs: which there are, which are on, what they hold - docs/conventions/data-packs.md.
//
// They are the server's one, and the hub's to change. A game asks (PackRequest: `/reload`, `/datapack`), a worker does what is
// long, and what comes of it goes to every game whole (PackWord): what there is and what is on, one thing that is never written
// again. One request is carried out after the other, so that there is one order of them, and one version at a time.
//
// **A new library is put in force for all at once** by the game that runs functions - the overworld's -, while every other stands
// (Game::Packs::put_in_force): what a `load` function does in another dimension finds the same packs there, and the program's
// tables, which every thread reads, are what that library says from one moment on. Whether it is in force that game says
// (Keeper::taken), and the hub goes on from there: it says what is on, and nothing is before that.
//
// The Keeper is the hub's, on its thread.
#pragma once

#include <atomic>
#include <deque>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "base/workers.hpp"
#include "server/dimensions.hpp"
#include "server/mail.hpp"
#include "server/packs/config_burst.hpp"
#include "server/packs/library.hpp"
#include "server/packs/repository.hpp"

namespace server {

// MailKind::kPacks, a game to the hub.
struct PackRequest final : Parcel {
    enum What : u8 {
        kReload,   // `/reload`: what is on read again, and what is new switched on
        kEnable,   // `/datapack enable`: `name`, at `where`
        kDisable,  // `/datapack disable`: `name`
        kLook,     // `/datapack list`: what there is looked at again (PackRepository.reload)
        kCreate,   // `/datapack create`: a new one called `name`, that says `description` of itself
        kWait,     // nothing: it is answered when all that was asked before it is done
    } what = kReload;
    enum Where : u8 { kTop, kAfter, kBefore, kLast, kFirst } where = kTop;
    u32 id = 0;          // the game's count of what it has asked: 1 and more
    std::string name;    // a pack's id; kCreate: the folder's name
    std::string beside;  // kAfter, kBefore: the pack that is on already
    std::vector<u8> description;
};

// MailKind::kPacks, the hub to a game.
struct PackWord final : Parcel {
    std::shared_ptr<const packs::Repository> repository;  // null: as it was
    // Of the game that runs functions: to be put in force, and what else is said here holds if it was. Null: as it was.
    std::shared_ptr<const packs::Library> library;
    enum Outcome : u8 { kDone, kFailed, kExists } outcome = kDone;
    u32 answers = 0;  // the request of this game's that this is the end of; 0: of none of its
};
// ...and what a game says of the library of that version.
struct PackTaken {
    enum What : u32 {
        kInForce,  // the game that was to put it in force has: it is every game's, and the tables are what it says
        kRefused,  // ...or could not, and nothing has changed
        kLetGo,    // it has taken it over, and has nothing of the one before any more
    };
    u32 version, what;
};

namespace packs {

class Keeper {
  public:
    // `io`: the hub's port of the workers. `burst`: what whoever logs in is told of the tags; null: nobody does (a test).
    Keeper(const Opened& opened, const Config& kept, base::Workers& io, Mail::Box& box, ConfigBurst* burst = nullptr);
    ~Keeper();
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;

    void ask(u32 game, std::unique_ptr<PackRequest> request);
    void taken(u32 game, const PackTaken& said);
    // Once a pass of the hub: what a worker has brought is handed out, and the next request begun. `there`: a bit for each game
    // (an owner) that has not stopped.
    void tend(u32 there);
    // The server stops: whoever reads gives up, nothing more is begun and nothing handed out. As soon as that is known: what the
    // games still have to write goes to the same workers.
    void stop();
    void finish();  // ...and is waited for

    const Config& config() const { return config_; }  // what world.json keeps

  private:
    struct Job;
    static void work(base::Task& t);
    static void done(base::Task& t);
    void begin();
    bool is_back();
    void hand_out(u32 there);

    base::Workers& io_;
    Mail::Box& box_;
    ConfigBurst* const burst_;
    Opened opened_;
    std::shared_ptr<const Repository> repository_;
    Config config_;
    // The library that every game is letting go of: the last to do so is this, for to free a big one is milliseconds, and the hub
    // has no tick.
    std::shared_ptr<const Library> previous_;
    u32 version_ = 0;
    struct Asked {
        u32 game;
        std::unique_ptr<PackRequest> request;
    };
    std::deque<Asked> asked_;
    std::unique_ptr<Job> job_;
    std::thread thread_;  // of a server that has one worker for what is long: the job's own (begin)
    enum : u8 {
        kNobody,   // the job is a worker's, or nobody has looked at what came of it
        kAsked,    // its library is to be put in force
        kInForce,  // it is
        kRefused,  // it could not be
    } stage_ = kNobody;
    std::vector<u32> has_;              // by owner: the version of the library that each game had when it last let go of one
    std::atomic<bool> give_up_{false};  // (written here alone, read by whoever reads the packs)
};

}  // namespace packs
}  // namespace server
