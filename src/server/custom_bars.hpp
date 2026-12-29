// SPDX-License-Identifier: GPL-3.0-or-later
// The boss bars that `/bossbar` makes - vanilla's CustomBossEvents -, as data: what each shows and to whom.
//
// They are the server's: kept in world.json by the hub, shown to a player in whichever dimension it is. Every game has a copy
// of them all, as of any setting (server/setting.hpp), and shows its own players the bars they are players of
// (server/commands/bossbar.cpp, through Game::bar_*). A change is one word (Setting::kBossBar and those behind it) that every
// copy applies the same way. What of a bar a command writes is a word of its own, so that two dimensions that write two
// things of one bar in one loop - a command block here its name, one there its value - lose neither:
//
//   kBossBar          that there is a bar of this id - which one, and its name - or none: by the id
//   kBossBarName ...  what one of them shows: by its UUID, which a bar that is made anew under the same id has not. A word
//                     about a bar that is gone meanwhile finds none.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "server/boss_bars.hpp"
#include "server/setting.hpp"

namespace server {

struct CustomBar {
    std::string id;        // Identifier.toString
    Uuid uuid{};           // what a client knows it by: made with the bar, and anew with every start ("UUID.randomUUID()")
    std::vector<u8> name;  // a component's tag
    bool visible = true;
    i32 value = 0, max = 100;
    u8 color = bar_color::kWhite, overlay = bar_overlay::kProgress;
    // (No command writes these; a vanilla world may have them.)
    bool darkens_screen = false, plays_music = false, makes_fog = false;
    std::vector<Uuid> players;  // CustomBossEvent.players: online or not; sorted (sort_players)
    u64 made = 0;               // the how-manieth of its CustomBars it is: of two in one bucket the elder comes first

    bool has(const Uuid& who) const;
    float progress() const;  // "Math.clamp((float)value / (float)max, 0, 1)": what setValue and setMax each leave it at
};

class CustomBars {
  public:
    // The largest name a bar is given: it goes to everybody who sees the bar, into lines of chat, and is kept by the hub and
    // the games as one of the last words they said (server/everyone.hpp: kMaxSaid). (How deep one is, its reader bounds.)
    static constexpr usize kMostName = 32u << 10;

    CustomBar* find(std::string_view id);
    CustomBar* find(const Uuid& uuid);
    const CustomBar* find(std::string_view id) const { return const_cast<CustomBars*>(this)->find(id); }
    const CustomBar* find(const Uuid& uuid) const { return const_cast<CustomBars*>(this)->find(uuid); }
    u32 size() const { return static_cast<u32>(bars_.size()); }
    // fn(CustomBar&), of each in no order - which may write everything of one but its id and its UUID.
    template <class F>
    void each(F&& fn) {
        for (auto& [id, bar] : bars_) fn(bar);
    }
    template <class F>
    void each(F&& fn) const {
        for (const auto& [id, bar] : bars_) fn(bar);
    }

    // CustomBossEvents.create, remove. A bar of that id that is there already goes for the new one. A bar stays where it is in
    // memory until it goes itself.
    CustomBar& put(CustomBar bar);
    bool take(std::string_view id);

    // The bars in the order CustomBossEvents hands them out, that of a HashMap by their ids: what `/bossbar list` says them
    // in, and the order in which they come onto a player's screen when it joins. `of`: only those this one is a player of.
    std::vector<const CustomBar*> in_order(const Uuid* of = nullptr) const;

    // ---- words. `key`: the word's (Unheard goes by it too).
    static Uuid key_of(std::string_view id);  // of kBossBar
    static std::vector<u8> made(const CustomBar& bar);
    static std::vector<u8> gone(std::string_view id);
    // A word applied. The bar it is about as it is now; null: it is gone, or there is none of that UUID. `gone`: the UUID of the
    // bar that had the id of a kBossBar, and is no more; as it was where there was none.
    CustomBar* apply(Setting setting, const Uuid& key, std::span<const u8> value, Uuid* gone = nullptr);

    // ---- as they are kept: CustomBossEvent.Packed, the tag vanilla has it as. `bar.id` and `bar.uuid` are the reader's
    // caller's. False: the codec would not have it.
    static void write(const CustomBar& bar, base::ByteBuf& out);  // a compound, nameless
    static bool read(nbt::Tag packed, CustomBar& bar);
    static std::string to_text(const CustomBar& bar);  // that tag as SNBT, in UTF-8 whatever its name holds
    // One that was kept, under its id - and from here on under a UUID of its own. False: it is none, or its id is none.
    bool put_kept(std::string_view id, nbt::Tag packed);
    bool put_kept(std::string_view id, std::string_view snbt);

  private:
    // By their ids, and the id of each UUID: a server may have thousands of them, and every word names one. (Cold: a command.)
    std::unordered_map<std::string, CustomBar> bars_;
    std::unordered_map<Uuid, std::string, UuidHash> ids_;
    u64 made_ = 0;  // how many there ever were: CustomBar::made
    u32 most_ = 0;  // how many there ever were at once: a HashMap's table grows and does not shrink
};

// Sorted, each once: CustomBar::players.
void sort_players(std::vector<Uuid>& players);

// The order in which a java.util.HashMap that has held `most` keys at once hands out keys of these hashCodes, which were put in
// in this order: bucket by bucket, in a bucket as they came. (A bucket of nine makes the table larger, or a tree: not here.)
std::vector<u32> hash_map_order(std::span<const u32> hashes, usize most);

inline constexpr std::string_view kBarColors[] = {"pink", "blue", "red", "green", "yellow", "purple", "white"};
inline constexpr std::string_view kBarOverlays[] = {"progress", "notched_6", "notched_10", "notched_12", "notched_20"};

}  // namespace server
