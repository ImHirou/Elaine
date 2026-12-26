// SPDX-License-Identifier: GPL-3.0-or-later
// /tag: TagCommand (26.3), and Entity.addTag / removeTag. The tags of an entity are the `Tags` its tag has (entity::Cold::tags),
// which `@e[tag=...]` asks for; a player's are kept in its file (server/save/player_data.hpp) and go with it.
//
// `add` and `remove` are about whom they name, and are run where those are. `list` reads: one game says what all of them have,
// wherever they are (cmd::Named::tags).
#include <algorithm>
#include <set>

#include "server/commands/assorted.hpp"
#include "server/commands/lists.hpp"
#include "server/save/player_data.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

namespace {

constexpr usize kMostTags = 1024;  // Entity.MAX_ENTITY_TAG_COUNT
// ...and the most bytes of them, which vanilla has no bound for: all of them are in its chunk or in its player's file, and go
// along to another dimension. (A `word` of a chat line has 256 letters at the most, one of a command block thirty-two thousand.)
constexpr usize kMostTagBytes = 256u << 10;

Text tr(std::string_view key) { return Text::translatable(key); }

}  // namespace

bool Game::Assorted::add_tag(Game& g, u32 row, const std::string& tag) {
    entity::Cold& c = g.ents_.make_cold(row);
    if (c.tags.size() >= kMostTags || std::find(c.tags.begin(), c.tags.end(), tag) != c.tags.end()) return false;
    usize bytes = tag.size();
    for (const std::string& has : c.tags) bytes += has.size();
    if (bytes > kMostTagBytes) return false;
    c.tags.push_back(tag);
    return true;
}

bool Game::Assorted::remove_tag(Game& g, u32 row, std::string_view tag) {
    if (!g.ents_.cold(row)) return false;
    std::vector<std::string>& tags = g.ents_.make_cold(row).tags;
    const auto at = std::find(tags.begin(), tags.end(), tag);
    if (at == tags.end()) return false;
    tags.erase(at);
    return true;
}

// addTag, removeTag: whom nothing was done to is not counted (ElementType.NON_ZERO).
bool Game::Assorted::change_tags(Invocation& in, const std::vector<u32>& slots, Tally& out) {
    Game& g = in.game;
    const bool adds = in.has("add");
    const std::string& tag = in.value("name")->text;
    // (A command block's line may have a word of sixty-four thousand letters. One that a player's file would not be read with is
    // nobody's; nor is there a string in a tag that is twice as long.)
    if (adds && tag.size() > record::kPlayerTagBytes) return in.fail(Text::literal("That tag is too long for this server"));
    for (const u32 slot : slots) {
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone || !(adds ? add_tag(g, row, tag) : remove_tag(g, row, tag))) continue;
        // (Its chunk is another than the one on the disk; a player's file is written by what is in it.)
        g.world_.mark_dirty(proto::floor_int(g.ents_.x[row]), proto::floor_int(g.ents_.z[row]));
        if (++out.count == 1 && in.heard())
            out.single = tr(adds ? "commands.tag.add.success.single" : "commands.tag.remove.success.single")
                             .arg(tag)
                             .arg(g.display_name(row));
    }
    if (!in.heard()) return true;  // (Commands::feedback: that nothing was changed is a failure all the same)
    out.multiple =
        tr(adds ? "commands.tag.add.success.multiple" : "commands.tag.remove.success.multiple").arg(tag).arg(Text::kHole);
    out.failed = tr(adds ? "commands.tag.add.failed" : "commands.tag.remove.failed");
    return true;
}

// listTags. "sendFeedback(source, false, ...)" goes by those that have any, whichever message it says: of whoever has none it is
// always "There are no tags on the 0 entities", one or many, and the message with a name for that is said of nobody.
i32 Game::Assorted::list_tags(Invocation& in) {
    Game& g = in.game;
    std::vector<cmd::Named> targets;
    if (!whom(in, "targets", targets)) return 0;
    std::set<std::string> tags;
    u32 having = 0;
    const cmd::Named* only = nullptr;
    for (const cmd::Named& n : targets) {
        const std::vector<std::string>* its = &n.tags;
        if (n.game == g.dimension_) {
            const u32 row = g.ents_.by_slot(n.slot);
            const entity::Cold* const c = row != kNone && g.ents_.uuid[row] == n.uuid ? g.ents_.cold(row) : nullptr;
            if (!c) continue;
            its = &c->tags;
        }
        if (its->empty()) continue;
        only = ++having == 1 ? &n : nullptr;
        tags.insert(its->begin(), its->end());
    }
    const i32 n = static_cast<i32>(tags.size());
    if (n == 0) {
        in.success(tr("commands.tag.list.multiple.empty").arg(0), false);
        return 0;
    }
    Text all = format_names({tags.begin(), tags.end()});
    if (only) {
        Text name = only->game == g.dimension_ ? g.display_name(g.ents_.by_slot(only->slot)) : Text::encoded(only->shown);
        in.success(tr("commands.tag.list.single.success").arg(std::move(name)).arg(n).arg(std::move(all)), false);
    } else {
        in.success(tr("commands.tag.list.multiple.success").arg(having).arg(n).arg(std::move(all)), false);
    }
    return n;
}

}  // namespace server
