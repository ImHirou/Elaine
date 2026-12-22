// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/custom_bars.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "crypto/auth.hpp"
#include "proto/identifier.hpp"
#include "server/save/tag_values.hpp"

namespace server {

namespace {

bool before(const Uuid& a, const Uuid& b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; }

// Identifier.hashCode: "31 * namespace.hashCode() + path.hashCode()", of names that are ASCII.
u32 identifier_hash(std::string_view id) {
    const auto of = [](std::string_view s) {
        u32 h = 0;
        for (const char c : s) h = 31 * h + static_cast<u8>(c);
        return h;
    };
    const usize colon = id.find(':');
    if (colon == std::string_view::npos) return 31 * of("minecraft") + of(id);
    return 31 * of(id.substr(0, colon)) + of(id.substr(colon + 1));
}

// Setting::kBossBar: is there one of this id, and which. The id and, of one that is there, its name follow.
struct BarWord {
    u8 there;
    u8 pad[3] = {};
    u32 id_len;
    u64 uuid_hi = 0, uuid_lo = 0;
};

std::vector<u8> bar_word(const BarWord& head, std::string_view id, std::span<const u8> name) {
    const u8* bytes = reinterpret_cast<const u8*>(&head);
    std::vector<u8> out(bytes, bytes + sizeof head);
    out.insert(out.end(), id.begin(), id.end());
    out.insert(out.end(), name.begin(), name.end());
    return out;
}

}  // namespace

bool CustomBar::has(const Uuid& who) const { return std::binary_search(players.begin(), players.end(), who, before); }

float CustomBar::progress() const {
    // Mth.clamp of floats: "value < min ? min : Math.min(value, max)" - which hands a NaN back (0 of 0: a file may say so).
    const float part = static_cast<float>(value) / static_cast<float>(max);
    return part < 0.0f ? 0.0f : part > 1.0f ? 1.0f : part;
}

void sort_players(std::vector<Uuid>& players) {
    std::sort(players.begin(), players.end(), before);
    players.erase(std::unique(players.begin(), players.end()), players.end());
}

std::vector<u32> hash_map_order(std::span<const u32> hashes, usize most) {
    usize table = 16;  // DEFAULT_INITIAL_CAPACITY; "if (++size > threshold) resize()", the threshold three quarters of it
    while (std::max(most, hashes.size()) > table / 4 * 3) table *= 2;
    const auto bucket = [&](u32 i) { return (hashes[i] ^ (hashes[i] >> 16)) & (table - 1); };  // HashMap.hash
    std::vector<u32> order(hashes.size());
    for (u32 i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return bucket(a) < bucket(b); });
    return order;
}

CustomBar* CustomBars::find(std::string_view id) {
    const auto at = bars_.find(std::string(id));
    return at == bars_.end() ? nullptr : &at->second;
}

CustomBar* CustomBars::find(const Uuid& uuid) {
    const auto at = ids_.find(uuid);
    return at == ids_.end() ? nullptr : find(std::string_view(at->second));
}

CustomBar& CustomBars::put(CustomBar bar) {
    take(bar.id);
    bar.made = ++made_;
    ids_[bar.uuid] = bar.id;
    CustomBar& now = bars_.emplace(bar.id, std::move(bar)).first->second;
    most_ = std::max(most_, size());
    return now;
}

bool CustomBars::take(std::string_view id) {
    const auto at = bars_.find(std::string(id));
    if (at == bars_.end()) return false;
    ids_.erase(at->second.uuid);
    bars_.erase(at);
    return true;
}

std::vector<const CustomBar*> CustomBars::in_order(const Uuid* of) const {
    std::vector<const CustomBar*> bars, out;
    each([&](const CustomBar& bar) {
        if (!of || bar.has(*of)) bars.push_back(&bar);
    });
    std::sort(bars.begin(), bars.end(), [](const CustomBar* a, const CustomBar* b) { return a->made < b->made; });
    std::vector<u32> hashes;
    hashes.reserve(bars.size());
    for (const CustomBar* bar : bars) hashes.push_back(identifier_hash(bar->id));
    out.reserve(bars.size());
    for (const u32 i : hash_map_order(hashes, most_)) out.push_back(bars[i]);
    return out;
}

// ---------------------------------------------------------------------------- words

// (A setting's key is two numbers, and an id is any length: the UUID a name makes.)
Uuid CustomBars::key_of(std::string_view id) { return crypto::offline_uuid(id); }

std::vector<u8> CustomBars::made(const CustomBar& bar) {
    return bar_word({1, {}, static_cast<u32>(bar.id.size()), bar.uuid.hi, bar.uuid.lo}, bar.id, bar.name);
}

std::vector<u8> CustomBars::gone(std::string_view id) { return bar_word({0, {}, static_cast<u32>(id.size())}, id, {}); }

CustomBar* CustomBars::apply(Setting setting, const Uuid& key, std::span<const u8> value, Uuid* gone) {
    if (setting == Setting::kBossBar) {
        BarWord word;
        if (value.size() < sizeof word) return nullptr;
        std::memcpy(&word, value.data(), sizeof word);
        const std::span<const u8> rest = value.subspan(sizeof word);
        if (word.id_len > rest.size()) return nullptr;
        const std::string_view id(reinterpret_cast<const char*>(rest.data()), word.id_len);
        if (const CustomBar* was = find(id); was && gone) *gone = was->uuid;
        if (!word.there) {
            take(id);
            return nullptr;
        }
        CustomBar bar;
        bar.id = id;
        bar.uuid = {word.uuid_hi, word.uuid_lo};
        bar.name.assign(rest.begin() + word.id_len, rest.end());
        return &put(std::move(bar));
    }
    CustomBar* bar = find(key);
    if (!bar) return nullptr;
    i64 number = 0;
    if (value.size() == sizeof number) std::memcpy(&number, value.data(), sizeof number);
    switch (setting) {
        case Setting::kBossBarName: bar->name.assign(value.begin(), value.end()); break;
        case Setting::kBossBarColor: bar->color = static_cast<u8>(number); break;
        case Setting::kBossBarStyle: bar->overlay = static_cast<u8>(number); break;
        case Setting::kBossBarValue: bar->value = static_cast<i32>(number); break;
        case Setting::kBossBarMax: bar->max = static_cast<i32>(number); break;
        case Setting::kBossBarVisible: bar->visible = number != 0; break;
        case Setting::kBossBarPlayers:
            bar->players.resize(value.size() / sizeof(Uuid));
            copy_bytes(bar->players.data(), value.data(), bar->players.size() * sizeof(Uuid));
            break;
        default: break;
    }
    return bar;
}

// ---------------------------------------------------------------------------- as they are kept

// CustomBossEvent.Packed.CODEC. (What is as the codec has it where nothing is said - optionalFieldOf - it does not write; all is
// written here, which it reads as well.)
void CustomBars::write(const CustomBar& bar, base::ByteBuf& out) {
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (!bar.name.empty()) w.put_raw("Name", static_cast<nbt::Type>(bar.name[0]), std::span<const u8>(bar.name).subspan(1));
    w.put_byte("Visible", bar.visible);
    w.put_int("Value", bar.value);
    w.put_int("Max", bar.max);
    w.put_string("Color", kBarColors[bar.color]);
    w.put_string("Overlay", kBarOverlays[bar.overlay]);
    w.put_byte("DarkenScreen", bar.darkens_screen);
    w.put_byte("PlayBossMusic", bar.plays_music);
    w.put_byte("CreateWorldFog", bar.makes_fog);
    w.begin_list("Players", bar.players.empty() ? nbt::kEnd : nbt::kIntArray, static_cast<u32>(bar.players.size()));
    for (const Uuid& who : bar.players) {
        w.put_int(4);
        for (const u64 half : {who.hi, who.lo}) {
            w.put_int(static_cast<i32>(half >> 32));
            w.put_int(static_cast<i32>(half));
        }
    }
    w.end_compound();
}

// Each field but the name may be left out, and then is what is written here (a bar that says nothing of it is not visible); one
// that is there and is none - a colour there is not, a number that is a word - is an error of the whole. (The name is a tag to
// this function: whether it is a component is asked where there is a thread for it, Game::load_bars.)
bool CustomBars::read(nbt::Tag packed, CustomBar& bar) {
    if (packed.type != nbt::kCompound) return false;
    bool ok = true;
    const auto number = [&](std::string_view key, i32 fallback) {
        const nbt::Tag t = packed.get(key);
        if (!t) return fallback;
        ok = ok && t.numeric();
        return t.numeric() ? t.as_int() : fallback;
    };
    const auto named = [&](std::string_view key, std::span<const std::string_view> names, u8 fallback) {
        if (!packed.get(key)) return fallback;
        const u8 at = named_entry(packed, key, names, false);
        ok = ok && at != 0;
        return at != 0 ? static_cast<u8>(at - 1) : fallback;
    };
    const nbt::Tag name = packed.get("Name");
    if (!name) return false;
    const std::span<const u8> bytes = name.bytes();
    bar.name.assign(1, static_cast<u8>(name.type));
    bar.name.insert(bar.name.end(), bytes.begin(), bytes.end());
    bar.visible = number("Visible", 0) != 0;
    bar.value = number("Value", 0);
    bar.max = number("Max", 100);
    bar.color = named("Color", kBarColors, bar_color::kWhite);
    bar.overlay = named("Overlay", kBarOverlays, bar_overlay::kProgress);
    bar.darkens_screen = number("DarkenScreen", 0) != 0;
    bar.plays_music = number("PlayBossMusic", 0) != 0;
    bar.makes_fog = number("CreateWorldFog", 0) != 0;
    bar.players.clear();
    if (const nbt::Tag players = packed.get("Players")) {
        if (!players.collection()) return false;
        for (const nbt::Tag who : players.elements()) ok = uuid_of(who, bar.players.emplace_back()) && ok;
        sort_players(bar.players);
    }
    return ok;
}

std::string CustomBars::to_text(const CustomBar& bar) {
    base::ByteBuf bytes;
    write(bar, bytes);
    nbt::Doc doc;
    std::string printed;
    if (doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        nbt::print_snbt(doc.root(), printed);
    // Half of a surrogate pair by itself - a Java string may hold one - is no UTF-8, and what is written into world.json has to
    // be: as SNBT escapes it. (It stands between quotes: nothing outside of them is other than ASCII.)
    std::string out;
    out.reserve(printed.size());
    for (usize i = 0; i < printed.size(); ++i) {
        const auto at = [&](usize k) { return static_cast<u32>(static_cast<u8>(printed[k])); };
        if (at(i) == 0xED && i + 2 < printed.size() && at(i + 1) >= 0xA0) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04X", 0xD000 | (at(i + 1) & 0x3F) << 6 | (at(i + 2) & 0x3F));
            out += escaped;
            i += 2;
        } else {
            out += printed[i];
        }
    }
    return out;
}

bool CustomBars::put_kept(std::string_view id, nbt::Tag packed) {
    proto::Identifier name;
    CustomBar bar;
    if (!proto::parse_identifier(id, name) || !read(packed, bar)) return false;
    bar.id.resize(name.size());
    name.put(reinterpret_cast<u8*>(bar.id.data()));
    bar.uuid = crypto::random_uuid();
    put(std::move(bar));
    return true;
}

bool CustomBars::put_kept(std::string_view id, std::string_view snbt) {
    base::ByteBuf bytes;
    nbt::SnbtError err;
    nbt::Doc doc;
    return nbt::read_snbt_fully(snbt, bytes, err) &&
           doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           put_kept(id, doc.root());
}

}  // namespace server
