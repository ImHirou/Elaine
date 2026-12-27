// SPDX-License-Identifier: GPL-3.0-or-later
// What every client is told as it is configured - the registries as the data packs have left them, and the tags -, made once and
// framed (proto::build_config_burst; docs/conventions/data-packs.md, "What a client is told"). A reactor's thread looks at it
// once a login. A `/reload` that has changed a tag has another made, which the hub puts in its place; who was told of the tags by
// the one before is told of them anew when it plays (Game::Packs::tell_some).
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/static_data.hpp"

namespace server::packs {

struct Library;

class ConfigBurst {
  public:
    struct Told {
        base::ByteBuf frames;  // one behind the other, as they are sent
        u32 tags = 1;          // Parts::tags of the library whose tags they have
    };

    // `brought`: Once::told, which is there for as long as this. `threshold`: network-compression-threshold. `features`: the
    // world's (Config::features), for good. Ahead of all else.
    void open(const proto::ToldEntries& brought, i32 threshold, std::vector<std::string> features) {
        brought_ = &brought, threshold_ = threshold, features_ = std::move(features);
    }
    const std::vector<std::string>& features() const { return features_; }
    // The one with the tags of that library: on any thread, and nobody is told it yet. Null, with `err`: it cannot be told.
    std::shared_ptr<const Told> made(const Library& library, std::string& err) const;

    std::shared_ptr<const Told> look() const {  // null: before the first set()
        std::lock_guard<std::mutex> lock(mutex_);
        return now_;
    }
    void set(std::shared_ptr<const Told> now) {
        std::lock_guard<std::mutex> lock(mutex_);
        now_.swap(now);  // (the one before goes behind the lock, if nobody looks at it)
    }

  private:
    const proto::ToldEntries* brought_ = nullptr;
    i32 threshold_ = -1;
    std::vector<std::string> features_;
    mutable std::mutex mutex_;  // a login, and a reload that has changed a tag: cold both
    std::shared_ptr<const Told> now_;
};

}  // namespace server::packs
