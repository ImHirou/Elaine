// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/keeper.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <utility>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "item/components.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/metadata.hpp"
#include "server/packs/reader.hpp"

namespace server::packs {

namespace fs = std::filesystem;

namespace {

// The game that runs functions: `load`, `tick`, what was put off.
constexpr u32 kRunner = owner_of_dimension(kOverworldDimension);

// DataPackCommand.createPack, but for what the command has asked of the name already.
PackWord::Outcome create(const Place& place, const PackRequest& what) {
    const fs::path folder = fs::path(place.folder) / what.name;
    std::error_code ec;
    if (fs::exists(fs::symlink_status(folder, ec))) return PackWord::kExists;
    const auto no = [&](const std::string& why) {
        LOG_WARN("Failed to create pack at %s: %s", place.folder.c_str(), why.c_str());
        return PackWord::kFailed;
    };
    if (place.folder.empty()) return no("the world is not kept");
    if (!place.writes) return no("the world is read and never written (saving.world)");
    if (!fs::create_directory(folder, ec) || !fs::create_directory(folder / "data", ec))
        return no(ec ? ec.message() : std::string("it is there already"));
    const std::string meta = new_metadata(what.description), path = (folder / "pack.mcmeta").string();
    FILE* f = std::fopen(path.c_str(), "wb");
    bool ok = f && std::fwrite(meta.data(), 1, meta.size(), f) == meta.size();
    if (f) ok = std::fclose(f) == 0 && ok;
    return ok ? PackWord::kDone : no(base::file_error());
}

}  // namespace

// ---------------------------------------------------------------------------- the hub's

// One request, while a worker has it: nobody else touches it.
struct Keeper::Job {
    u32 game;
    std::unique_ptr<PackRequest> request;
    Repository all;
    Config kept;
    Opened opened;
    u32 version = 0;
    const std::atomic<bool>* give_up = nullptr;
    // What came of it.
    bool looked = false;  // `all` is another than it was
    std::atomic<bool> back{false};
    std::shared_ptr<const Library> library;
    PackWord::Outcome outcome = PackWord::kDone;
};

Keeper::Keeper(const Opened& opened, const Config& kept, base::Workers& io, Mail::Box& box)
    : io_(io), box_(box), opened_(opened), repository_(opened.repository), config_(kept) {
    if (opened_.library) version_ = opened_.library->version;
    if (repository_) return;
    auto none = std::make_shared<Repository>();
    none->available = discover({});
    configure(*none, {}, false);
    repository_ = std::move(none);
}

Keeper::~Keeper() { finish(); }

void Keeper::ask(u32 game, std::unique_ptr<PackRequest> request) {
    if (!give_up_.load(std::memory_order_relaxed)) asked_.push_back({game, std::move(request)});
}

void Keeper::taken(u32 game, u32 version) {
    if (version != version_) return;
    waits_ &= ~(1u << game);
    if (game == kRunner) previous_.reset();  // (the last to take it over)
}

// What a reading is worth to the workers' scale, where to read a chunk is 2 and to make an area of them 160 (world::GenPipeline):
// seconds. Nobody goes behind it while there is another worker.
constexpr u32 kNobodyBehind = 1u << 20;

void Keeper::begin() {
    // (Whoever asked for nothing is through when all before it are.)
    while (!asked_.empty() && asked_.front().request->what == PackRequest::kWait) {
        auto word = std::make_unique<PackWord>();
        word->answers = asked_.front().request->id;
        box_.send(asked_.front().game, MailKind::kPacks, {}, std::move(word));
        asked_.pop_front();
    }
    if (asked_.empty()) return;
    job_ = std::make_unique<Job>();
    Job& job = *job_;
    job.game = asked_.front().game;
    job.request = std::move(asked_.front().request);
    asked_.pop_front();
    job.all = *repository_;
    job.kept = config_;
    job.opened = opened_;
    job.version = version_ + 1;
    job.give_up = &give_up_;
    base::Task task{&work, &done, this, &job, 0, 0, 0, 0};
    if (io_.long_threads() != 1) {  // (none: at once, a test's)
        io_.submit_long(task, kNobodyBehind);
        return;
    }
    // One worker makes the chunks of every dimension and writes them: it is not kept for seconds.
    thread_ = std::thread([task, &job, &bell = box_.bell()]() mutable {
        base::set_thread_name("packs");
        base::set_thread_background();
        work(task);
        job.back.store(true, std::memory_order_release);
        bell.ring();
    });
}

// What was begun is over, and whoever did it has let go of it.
bool Keeper::is_back() {
    if (!job_->back.load(std::memory_order_acquire)) return false;
    if (thread_.joinable()) thread_.join();
    return true;
}

void Keeper::work(base::Task& t) {
    Job& job = *static_cast<Job*>(t.data);
    const PackRequest& ask = *job.request;
    // What reads a text, a line or a predicate may put a stack together to look at it: a store of this thread's, for as long as
    // it reads.
    std::optional<item::Patches> stacks;
    std::optional<item::ThreadPatches> threads;
    if (!item::t_patches) threads.emplace(stacks.emplace());
    std::vector<std::string> on = job.all.selected;
    switch (ask.what) {
        case PackRequest::kCreate: job.outcome = create(job.opened.place, ask); return;
        case PackRequest::kLook:
            reload(job.all, job.opened.place, job.give_up);
            job.looked = true;
            return;
        case PackRequest::kReload:
            reload(job.all, job.opened.place, job.give_up);
            job.looked = true;
            on = with_new(job.all, job.kept);
            break;
        case PackRequest::kDisable: std::erase(on, ask.name); break;
        case PackRequest::kEnable: {
            // (Another game may have switched it on, or the one beside it off, since the command looked.)
            if (std::find(on.begin(), on.end(), ask.name) != on.end()) break;
            auto at = on.end();
            if (ask.where == PackRequest::kFirst) at = on.begin();
            if (ask.where == PackRequest::kAfter || ask.where == PackRequest::kBefore) {
                at = std::find(on.begin(), on.end(), ask.beside);
                if (ask.where == PackRequest::kAfter && at != on.end()) ++at;
            }
            on.insert(at, ask.name);
            break;
        }
        case PackRequest::kWait: return;  // (nobody's work)
    }
    // MinecraftServer.reloadResources: the packs that are to be on laid over one another anew, and out of that everything that a
    // reload reads. (What was read once, before the world was opened, is not looked at: server/packs/start.hpp.)
    u32 broken = 0;
    std::vector<Pack> packs = job.all.those(on);
    std::optional<const Resources> resources;
    if (!only_own(packs)) resources.emplace(std::move(packs), &lies_there_at_a_reload, job.give_up);
    std::shared_ptr<const Library> made = read_library(resources ? &*resources : nullptr, {job.opened.level, job.opened.commands},
                                                       job.version, broken, job.opened.library.get());
    if (!made) {
        if (resources->may().given_up())
            LOG_INFO("The data packs are read no further: the server stops");
        else
            LOG_ERROR("Failed to execute reload: the data pack %s is not read, for %s. What there was is kept",
                      resources->refused().id.c_str(), resources->may().why().c_str());
        job.outcome = PackWord::kFailed;
        return;
    }
    if (broken) {  // "Failed to load registries due to errors"
        LOG_WARN("Failed to execute reload: %u of what the data packs hold cannot be read (above). What there was is kept",
                 broken);
        job.outcome = PackWord::kFailed;
        return;
    }
    job.library = std::move(made);
    job.all.selected = std::move(on);
    job.looked = true;
}

void Keeper::done(base::Task& t) { static_cast<Job*>(t.data)->back.store(true, std::memory_order_release); }

// `library`: with the one that is new.
void Keeper::say(u32 game, bool library, u32 there) {
    if (!(there >> game & 1)) return;
    const bool answers = game == job_->game;
    if (!library && !job_->looked && !answers) return;
    auto word = std::make_unique<PackWord>();
    if (job_->looked) word->repository = repository_;
    if (library) word->library = job_->library;
    if (answers) word->answers = job_->request->id, word->outcome = job_->outcome;
    box_.send(game, MailKind::kPacks, {}, std::move(word));
}

void Keeper::hand_out(u32 there) {
    if (job_->looked) repository_ = std::make_shared<const Repository>(std::move(job_->all));
    const bool library = job_->library != nullptr;
    if (library) {
        version_ = job_->version;
        previous_ = std::exchange(opened_.library, job_->library);
        config_ = repository_->config();
    }
    for (u32 game = 1; game < box_.owners(); ++game) {
        if (library && game == kRunner) continue;
        say(game, library, there);
        if (library) waits_ |= 1u << game;
    }
}

void Keeper::tend(u32 loops, u32 there) {
    if (LIKELY(!job_ && asked_.empty()) || UNLIKELY(give_up_.load(std::memory_order_relaxed))) return;
    if (!job_) begin();
    if (!job_ || !is_back()) return;
    if (!std::exchange(handed_, true)) hand_out(there);
    if (job_->library) {
        if ((waits_ & loops) != 0) return;
        waits_ = 0;
        say(kRunner, true, there);
    }
    handed_ = false;
    job_.reset();
    begin();
}

void Keeper::stop() {
    give_up_.store(true, std::memory_order_relaxed);
    asked_.clear();
}

void Keeper::finish() {
    stop();
    while (job_ && !is_back()) {
        if (thread_.joinable())
            thread_.join();
        else
            io_.drain();
    }
    job_.reset();
}

}  // namespace server::packs
