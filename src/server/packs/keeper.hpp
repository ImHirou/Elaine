// SPDX-License-Identifier: GPL-3.0-or-later
// The data packs of a server that runs: which there are, which are on, what they hold - docs/conventions/data-packs.md.
//
// They are the server's one, and the hub's to change. A game asks (PackRequest: `/reload`, `/datapack`), a worker does what is
// long, and what comes of it goes to every game whole (PackWord): what there is and what is on as one thing that is never written
// again, what the packs hold as another. One request is carried out after the other, so that there is one order of them, and one
// version at a time.
//
// **A new library is taken over by the game that runs functions last** - the overworld's -, when every other has said that it
// has it (Keeper::taken): what a `load` function does in another dimension finds the same packs there.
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

// MailKind::kPacks, the hub to a game. (A game answers the one that brings a library with the version it has taken: PackTaken.)
struct PackWord final : Parcel {
    std::shared_ptr<const packs::Repository> repository;  // null: as it was
    std::shared_ptr<const packs::Library> library;        // null: as it was
    enum Outcome : u8 { kDone, kFailed, kExists } outcome = kDone;
    u32 answers = 0;  // the request of this game's that this is the end of; 0: of none of its
};
struct PackTaken {
    u32 version;
};

namespace packs {

class Keeper {
  public:
    // `io`: the hub's port of the workers.
    Keeper(const Opened& opened, const Config& kept, base::Workers& io, Mail::Box& box);
    ~Keeper();
    Keeper(const Keeper&) = delete;
    Keeper& operator=(const Keeper&) = delete;

    void ask(u32 game, std::unique_ptr<PackRequest> request);
    void taken(u32 game, u32 version);  // a game has the library of that version
    // Once a pass of the hub: what a worker has brought is handed out, and the next request begun. `loops`: a bit for each game
    // (an owner) that is there and ticks - of one that stands, or has stopped, nothing is waited for; `there`: ...that is there
    // at all.
    void tend(u32 loops, u32 there);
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
    void say(u32 game, bool library, u32 there);

    base::Workers& io_;
    Mail::Box& box_;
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
    // What came of the job was handed to every game - of a library, to every one but the game that runs functions -, and who has
    // not said yet that it has it.
    bool handed_ = false;
    u32 waits_ = 0;
    std::atomic<bool> give_up_{false};  // (written here alone, read by whoever reads the packs)
};

}  // namespace packs
}  // namespace server
