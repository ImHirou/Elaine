// SPDX-License-Identifier: GPL-3.0-or-later
// Maps. From the 26.3 jar: MapItemSavedData, MapBanner, MapItem (inventoryTick, update, useOn,
// renderBiomePreviewMap, applyNewSavedData), MapIndex, ServerPlayer.doTick's
// synchronizeSpecialItemUpdates, ExplorationMapFunction and what it asks of
// ChunkGenerator.findNearestMapStructure (worldgen/locate.hpp).
//
// A map out of a loot table is made where vanilla makes it - while the container is filled - but
// where it leads is found before that, on a worker: vanilla searches on the server's thread, and
// the server stands still for as long as a rare structure takes to find. So a container whose
// table is about to make a map is filled, and opens, a few ticks after the click that asked
// (Game::MapWork): which maps the table will make is known from its draws alone, each is searched
// for in turn, and then the table is run with the answers at hand.
#include "server/items/maps.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <utility>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "server/dimensions.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_level.hpp"
#include "worldgen/random.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;

// ---------------------------------------------------------------------------- a map by itself

u32 map_decoration_type(std::string_view name) {
    const auto* const first = std::begin(gen::static_registry::kMapDecorationTypeNames);
    const auto* const last = std::end(gen::static_registry::kMapDecorationTypeNames);
    const auto* const at = std::find(first, last, name);
    return at == last ? 0xFFu : static_cast<u32>(at - first);
}

namespace {

// MapDecorationTypes.PLAYER, PLAYER_OFF_MAP, PLAYER_OFF_LIMITS
u32 player_mark() {
    static const u32 id = map_decoration_type("minecraft:player");
    return id;
}
u32 off_map_mark() {
    static const u32 id = map_decoration_type("minecraft:player_off_map");
    return id;
}
u32 off_limits_mark() {
    static const u32 id = map_decoration_type("minecraft:player_off_limits");
    return id;
}

// MapItemSavedData.clampMapCoordinate (a stack may say that its mark is at NaN: "(byte)(int)", nought)
i8 clamp_coordinate(float from_center) {
    if (from_center <= -63.0f) return -128;
    if (from_center >= 63.0f) return 127;
    return static_cast<i8>(java_int(static_cast<double>(from_center * 2.0f) + 0.5));
}
u32 frame_mark() {
    static const u32 id = map_decoration_type("minecraft:frame");
    return id;
}
// MapDecorationTypes.WHITE_BANNER...: MapBanner.getDecoration, by its colour
u32 banner_mark(u32 color) {
    static const u32 white = map_decoration_type("minecraft:banner_white");
    return white + color;
}
// isInsideMap
bool inside(float xd, float yd) { return xd >= -63.0f && yd >= -63.0f && xd <= 63.0f && yd <= 63.0f; }
}  // namespace

// PLAYER, FRAME, RED_MARKER, BLUE_MARKER, PLAYER_OFF_MAP, PLAYER_OFF_LIMITS and the sixteen banners: "register(..., trackCount)".
bool map_mark_counts(u32 type) {
    static const u64 counted = [] {
        u64 bits = 0;
        const auto& names = gen::static_registry::kMapDecorationTypeNames;
        static_assert(std::size(gen::static_registry::kMapDecorationTypeNames) <= 64);
        for (u32 i = 0; i < std::size(names); ++i)
            for (const std::string_view one :
                 {"player", "frame", "red_marker", "blue_marker", "player_off_map", "player_off_limits"})
                bits |= u64{names[i].substr(10) == one} << i;
        for (u32 c = 0; c < MapData::kColors; ++c) bits |= u64{1} << banner_mark(c);
        return bits;
    }();
    return type < 64 && (counted >> type & 1) != 0;
}

i8 map_turn(double yrot) {
    const double adjusted = yrot < 0.0 ? yrot - 8.0 : yrot + 8.0;
    return static_cast<i8>(java_int(adjusted * 16.0 / 360.0) & 15);  // (MapDecoration's constructor: "rot = (byte)(rot & 15)")
}

i8 map_spin(u64 game_time) {
    const u32 s = static_cast<u32>(game_time / 10);  // "(int)(level.getGameTime() / 10L)", and ints that wrap
    return static_cast<i8>(static_cast<i32>(s * s * 34187121u + s * 121u) >> 15 & 15);
}

MapData::Holder* MapData::find_holder(const Uuid& who, u32 near) {
    if (near < carried_by.size() && carried_by[near].who == who) return &carried_by[near];
    for (Holder& h : carried_by)
        if (h.who == who) return &h;
    return nullptr;
}

MapData::Holder* MapData::watcher(u8 game) {
    for (Holder& h : carried_by)
        if (h.game == game) return &h;
    return nullptr;
}

bool MapData::holds(u64 key) const {
    return std::any_of(carried_by.begin(), carried_by.end(),
                       [&](const Holder& h) { return h.game == Holder::kPlayer && h.key == key; });
}
bool MapData::carried_since(u64 tick) const {
    return std::any_of(carried_by.begin(), carried_by.end(),
                       [&](const Holder& h) { return h.game == Holder::kPlayer && h.ticked >= tick; });
}
bool MapData::carried_elsewhere() const {
    return std::any_of(absent.begin(), absent.end(), [](const Absent& a) { return a.there != 0; });
}
bool MapData::tended() const {
    return std::any_of(carried_by.begin(), carried_by.end(), [](const Holder& h) { return h.watches(); }) ||
           std::any_of(absent.begin(), absent.end(), [](const Absent& a) { return (a.there & Absent::kOnItsWay) != 0; });
}

static std::vector<MapData::Said> said_of(const std::vector<MapData::Holder>& holders) {
    std::vector<MapData::Said> said;
    for (const MapData::Holder& h : holders)
        said.push_back({h.key, h.life,
                        h.game == MapData::Holder::kFrames ? MapData::Said::kFramed
                        : h.hides                          ? MapData::Said::kHides
                                                           : MapData::Said::kCarries});
    return said;
}

bool MapData::has_word(bool again) const { return !gone.empty() || (again && !known) || said_of(carried_by) != told; }

std::vector<MapData::Said> MapData::take_word() {
    told = said_of(carried_by);
    std::vector<Said> word = told;
    word.insert(word.end(), gone.begin(), gone.end());
    gone.clear();
    return word;
}

void MapData::hear_word(u8 from, std::span<const Said> said, bool whole, u64 now) {
    const u32 of = 1u << from;
    for (Absent& a : absent) a.there &= ~of;  // (...but for those it says something of:)
    bool carried = false;
    for (const Said& s : said) {
        carried |= s.what != Said::kGoneOn;
        if (s.what == Said::kFramed || holds(s.key)) continue;  // (nobody; and: it has come here since)
        auto a = std::find_if(absent.begin(), absent.end(), [&](const Absent& o) { return o.key == s.key && o.life == s.life; });
        if (s.what == Said::kGoneOn) {
            // (Where it went may have been heard of first. And one that was never said to have carried it has no mark.)
            if (a == absent.end() || a->there != 0) continue;
            a->there = Absent::kOnItsWay;
            a->hiding = (a->hiding & of) != 0 ? Absent::kOnItsWay : 0;
            a->until = now + Absent::kWait;
            continue;
        }
        Absent& who = a != absent.end() ? *a : absent.emplace_back(Absent{s.key, s.life});
        who.there = (who.there & ~Absent::kOnItsWay) | of;
        who.hiding = (who.hiding & ~of) | (s.what == Said::kHides ? of : 0);
    }
    Holder* h = watcher(from);
    if (!carried) {
        if (h) carried_by.erase(carried_by.begin() + (h - carried_by.data()));
    } else if (!h) {
        h = &carried_by.emplace_back();
        h->who = Uuid{~0ull, from};
        h->game = from;
    } else if (whole) {  // (what that game was told before was for a copy it has let go of)
        h->all_of_it();
    }
    look_at_absent(carried_since(now));
}

void MapData::look_at_absent(bool here) {
    const auto there = std::count_if(absent.begin(), absent.end(), [](const Absent& a) { return a.there != 0; });
    if (!here && there == 0) return;
    std::erase_if(absent, [&](const Absent& a) {
        // "if (!otherPlayer.equals(tickingPlayer) && hasMapInvisibilityItemEquipped(otherPlayer)) removeDecoration(...)"
        const bool dropped = a.there == 0;
        if (dropped || (a.hides() && (here || there > 1)))
            // (...unless what is there by that name is a stack's own mark: that one stays)
            if (const u32 i = find_decoration(a.key); i < decorations.size() && decorations[i].shown != decorations[i].brought)
                remove_decoration(a.key);
        return dropped;
    });
}

void MapData::stop_waiting(u64 now) {
    bool any = false;
    for (Absent& a : absent)
        if ((a.there & Absent::kOnItsWay) != 0 && a.until <= now) a.there = 0, any = true;
    if (any) look_at_absent(carried_since(now));
}

bool MapData::leaves(const Uuid& who, bool on, bool hides, u64 now) {
    const auto h = std::find_if(carried_by.begin(), carried_by.end(), [&](const Holder& o) { return o.who == who; });
    if (h == carried_by.end()) return false;
    const u64 key = h->key, life = h->life;
    const bool carries = h->ticked + 1 >= now;  // (in its last loop, which was this one or the one before)
    carried_by.erase(h);
    if (foreign) {
        const Said word{key, life, Said::kGoneOn};
        if (on && std::find(gone.begin(), gone.end(), word) == gone.end()) gone.push_back(word);
    } else if (!on) {
        // (The next look would find it removed - "otherPlayer.isRemoved()" - and nobody sees the map before that.)
        remove_decoration(key);
    } else if (has(key)) {
        const u32 way = Absent::kOnItsWay;
        absent.push_back({key, life, carries ? way : 0, hides ? way : 0, now + Absent::kWait});
        look_at_absent(carried_since(now - 1));
    }
    return true;
}

MapData::Holder& MapData::holder(const Uuid& who, std::string_view name, u64 life) {
    if (Holder* h = find_holder(who)) return *h;
    const u64 key = key_of(name);
    // It was one in another dimension: it is here now. As another ServerPlayer it was off the map when it was looked for.
    std::erase_if(absent, [&](const Absent& a) {
        if (a.key != key) return false;
        if (a.life != life) remove_decoration(key);
        return true;
    });
    Holder& h = carried_by.emplace_back();
    h.who = who;
    h.key = key;
    h.life = life;
    return h;
}

bool MapData::update_color(i32 x, i32 y, u8 color) {
    const usize at = static_cast<usize>(x + y * kSide);
    if (colors[at] == color) return false;
    colors.set(at, color);
    unsaved = true;
    for (Holder& h : carried_by) {  // setColorsDirty: HoldingPlayer.markColorsDirty
        if (h.dirty_data) {
            h.min_x = std::min(h.min_x, x), h.min_y = std::min(h.min_y, y);
            h.max_x = std::max(h.max_x, x), h.max_y = std::max(h.max_y, y);
        } else {
            h.dirty_data = true;
            h.min_x = h.max_x = x, h.min_y = h.max_y = y;
        }
    }
    return true;
}

u32 MapData::find_decoration(u64 key, u32 near) const {
    const u32 n = static_cast<u32>(decorations.size());
    if (near < n && decorations[near].key == key) return near;
    if (n != 0 && decorations[n - 1].key == key) return n - 1;  // (one that comes and goes with every turn: Look::shown)
    for (u32 i = 0; i < n; ++i)
        if (decorations[i].key == key) return i;
    return n;
}

MapData::Mark MapData::place(u32 type, double x, double z, i8 rot) const {
    const i32 scaling = 1 << scale;
    const float xd = static_cast<float>(x - static_cast<double>(center_x)) / static_cast<float>(scaling);
    const float yd = static_cast<float>(z - static_cast<double>(center_z)) / static_cast<float>(scaling);
    // A player is on the map, at its edge (near), or - on a map that tracks without limit - beyond it; anything else is on
    // it, or at its edge on such a map.
    u32 shown = type;
    if (type == player_mark()) {
        if (!inside(xd, yd)) {
            if (std::fabs(xd) < 320.0f && std::fabs(yd) < 320.0f)
                shown = off_map_mark();
            else if (unlimited)
                shown = off_limits_mark();
            else
                return {};
        }
    } else if (!inside(xd, yd) && !unlimited) {
        return {};
    }
    return {static_cast<u8>(shown), clamp_coordinate(xd), clamp_coordinate(yd), rot};
}

void MapData::add_decoration(u32 type, u64 key, double x, double z, i8 rot, u32* at) {
    const Mark mark = place(type, x, z, rot);
    if (!mark) return remove_decoration(key);
    const u32 i = find_decoration(key, at ? *at : 0);
    if (at) *at = i;
    if (i == decorations.size())
        decorations.push_back({key, mark, {}});
    else if (decorations[i].shown == mark)
        return;
    else
        decorations[i].shown = mark;
    ++marks;  // setDecorationsDirty
}

void MapData::remove_decoration(u64 key) {
    if (const u32 i = find_decoration(key); i < decorations.size()) {
        const Mark brought = decorations[i].brought;
        decorations.erase(decorations.begin() + i);
        // The next who carries the stack that brought a mark of this name finds the map without one and puts it on again
        // (tickCarriedBy: "if (!this.decorations.containsKey(id))"). A stack is looked at once here: the map remembers.
        if (brought) decorations.push_back({key, brought, brought});
    }
    ++marks;  // setDecorationsDirty, whether there was one or not
}

bool MapData::bring_decoration(u32 type, u64 key, double x, double z, i8 rot) {
    const Mark mark = place(type, x, z, rot);
    if (!mark) return false;
    if (const u32 i = find_decoration(key); i < decorations.size()) {
        if (decorations[i].brought) return false;
        decorations[i].brought = mark;  // (a player of that name is on the map, and stays)
        return true;
    }
    decorations.push_back({key, mark, mark});
    ++marks;
    return true;
}

u64 MapData::frame_key(i32 x, i32 y, i32 z) {
    // ("frame-" + pos.getX() + "," + pos.getY() + "," + pos.getZ(), which is what it is kept by; its mark vanilla has under the
    // number of the entity, which is another whenever that comes back)
    return key_of("frame-" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z));
}

u64 MapData::put_frame(const Frame& frame, i8 rot) {
    const auto at = std::find_if(frames.begin(), frames.end(),
                                 [&](const Frame& f) { return f.x == frame.x && f.y == frame.y && f.z == frame.z; });
    if (at == frames.end()) {
        if (frames.size() > kMostTracked) return 0;
        frames.push_back(frame);
        unsaved = true;
    } else if (*at != frame) {
        *at = frame;
        unsaved = true;
    }
    const u64 key = frame_key(frame.x, frame.y, frame.z);
    add_decoration(frame_mark(), key, frame.x, frame.z, rot);
    return has(key) ? key : 0;
}

void MapData::turn_frame(u64 key, i32 x, i32 z, i8 rot, u32* at) { add_decoration(frame_mark(), key, x, z, rot, at); }

void MapData::take_frame(i32 x, i32 y, i32 z) {
    if (std::erase_if(frames, [&](const Frame& f) { return f.x == x && f.y == y && f.z == z; }) == 0) return;
    remove_decoration(frame_key(x, y, z));
    unsaved = true;
}

bool MapData::full_of_marks() const {
    return std::count_if(decorations.begin(), decorations.end(),
                         [](const Decoration& d) { return map_mark_counts(d.shown.type); }) > static_cast<i64>(kMostTracked);
}

u64 MapData::banner_key(i32 x, i32 y, i32 z) {
    // "banner-" + pos.getX() + "," + pos.getY() + "," + pos.getZ()
    char id[48];
    return key_of({id, static_cast<usize>(std::snprintf(id, sizeof id, "banner-%d,%d,%d", x, y, z))});
}

bool MapData::reaches(i32 x, i32 z) const {
    const double scaling = 1 << scale;
    const double xd = (static_cast<double>(x) + 0.5 - static_cast<double>(center_x)) / scaling;
    const double yd = (static_cast<double>(z) + 0.5 - static_cast<double>(center_z)) / scaling;
    return xd >= -63.0 && yd >= -63.0 && xd <= 63.0 && yd <= 63.0;
}

bool MapData::toggle_banner(Banner banner, i8 rot) {
    if (!reaches(banner.x, banner.z) || banner.color >= kColors) return false;
    banner.key = banner_key(banner.x, banner.y, banner.z);
    const auto at = std::find_if(banners.begin(), banners.end(), [&](const Banner& b) { return b.key == banner.key; });
    // "if (this.bannerMarkers.remove(banner.getId(), banner))": the one it is; of another colour or name it is another.
    if (at != banners.end() && at->same_as(banner)) {
        remove_banner(static_cast<u32>(at - banners.begin()));
        return true;
    }
    if (full_of_marks()) return false;  // isTrackedCountOverLimit
    usize names = banner.name.size();
    for (const Banner& b : banners) names += b.key == banner.key ? 0 : b.name.size();
    if (names > kMostNames) banner.name.clear();
    const u32 type = banner_mark(banner.color);
    const double x = banner.x + 0.5, z = banner.z + 0.5;
    const u64 key = banner.key;
    if (at != banners.end()) {
        if (at->named != banner.named) ++marks;  // (a decoration with another name is another: setDecorationsDirty)
        *at = std::move(banner);
    } else {
        banners.push_back(std::move(banner));
    }
    add_decoration(type, key, x, z, rot);
    ++banner_changes;
    unsaved = true;
    return true;
}

void MapData::remove_banner(u32 at) {
    const u64 key = banners[at].key;
    banners.erase(banners.begin() + at);
    ++banner_changes;
    remove_decoration(key);
    unsaved = true;
}

u32 MapData::banner_of(const Decoration& d, u32& near) const {
    const u32 n = static_cast<u32>(banners.size());
    if (n == 0 || d.shown.type - banner_mark(0) >= kColors) return n;
    // (A stack may bring a thousand marks that look like banners: those are not looked for, but where one is expected.)
    if (d.brought && d.brought == d.shown && banners[near < n ? near : 0].key != d.key) return n;
    for (u32 i = 0; i < n; ++i) {
        const u32 at = near + i < n ? near + i : near + i - n;
        if (banners[at].key != d.key) continue;
        near = at + 1 < n ? at + 1 : 0;
        // (A stack's own mark by that name, where the banner's could not be put, is of none.)
        return d.shown.type == banner_mark(banners[at].color) ? at : n;
    }
    return n;
}

std::span<const u8> MapData::name_of(const Decoration& d, u32& near) const {
    const u32 at = banner_of(d, near);
    return at < banners.size() ? std::span<const u8>(banners[at].name) : std::span<const u8>();
}

namespace {

template <class T>
void put_raw(std::vector<u8>& out, const T& v) {
    const usize at = out.size();
    out.resize(at + sizeof v);
    std::memcpy(&out[at], &v, sizeof v);
}
template <class T>
bool take_raw(std::span<const u8>& in, T& v) {
    if (in.size() < sizeof v) return false;
    std::memcpy(&v, in.data(), sizeof v);
    in = in.subspan(sizeof v);
    return true;
}

}  // namespace

void put_marks(const MapData& map, MapData::Holder& h, u64 hidden, MapPart& part, std::vector<u8>& tail) {
    if (h.banners != map.banner_changes) {
        h.banners = map.banner_changes;
        part.has_banners = 1;
        part.banners = static_cast<u32>(map.banners.size());
        for (const MapData::Banner& b : map.banners) {
            put_raw(tail, b.color);
            put_raw(tail, static_cast<u32>(b.name.size()));
            tail.insert(tail.end(), b.name.begin(), b.name.end());
        }
    }
    h.marks = map.marks;
    part.has_marks = 1;
    tail.reserve(tail.size() + map.decorations.size() * (sizeof(MapData::Mark) + sizeof(u32)));
    u32 near = 0;
    for (const MapData::Decoration& d : map.decorations) {
        const MapData::Mark mark = d.key == hidden ? d.brought : d.shown;
        if (!mark) continue;
        const u32 banner = map.banner_of(d, near);
        put_raw(tail, mark);
        put_raw(tail, banner < map.banners.size() ? banner + 1 : 0u);
        ++part.marks;
    }
}

void take_marks(MapData& map, const MapPart& part, std::span<const u8> tail) {
    // (Nobody asks a copy for a mark by a name: its keys are numbers, a banner's beyond those of the others.)
    constexpr u64 kBanner = 1ull << 63;
    if (part.has_banners) {
        map.banners.clear();
        for (u32 i = 0; i < part.banners; ++i) {
            u8 color;
            u32 length;
            if (!take_raw(tail, color) || !take_raw(tail, length) || length > tail.size()) return;
            MapData::Banner& b = map.banners.emplace_back();
            b.color = color;
            b.key = kBanner | i;
            b.name.assign(tail.begin(), tail.begin() + static_cast<std::ptrdiff_t>(length));
            tail = tail.subspan(length);
        }
    }
    if (!part.has_marks) return;
    map.decorations.clear();
    for (u32 i = 0; i < part.marks; ++i) {
        MapData::Mark mark;
        u32 banner;
        if (!take_raw(tail, mark) || !take_raw(tail, banner)) break;
        map.decorations.push_back({banner != 0 ? kBanner | (banner - 1) : i, mark, {}});
    }
    ++map.marks;
}

void map_preview(const u8* watery, MapData& map) {
    namespace mc = map_color;
    const auto water = [&](i32 x, i32 z) { return watery[z * 128 + x] != 0; };
    for (i32 mx = 1; mx < 127; ++mx) {
        for (i32 mz = 1; mz < 127; ++mz) {
            i32 count = 0;
            for (i32 dx = -1; dx < 2; ++dx)
                for (i32 dz = -1; dz < 2; ++dz)
                    if ((dx != 0 || dz != 0) && water(mx + dx, mz + dz)) ++count;
            u32 brightness = mc::kLowest, color = mc::kNone;
            if (water(mx, mz)) {
                color = mc::kOrange;
                if (count > 7 && mz % 2 == 0) {
                    switch ((mx + static_cast<i32>(phys::mth_sin(static_cast<double>(static_cast<float>(mz) + 0.0f)) * 7.0f)) /
                            8 % 5) {
                        case 0:
                        case 4: brightness = mc::kLow; break;
                        case 1:
                        case 3: brightness = mc::kNormal; break;
                        case 2: brightness = mc::kHigh; break;
                        default: break;
                    }
                } else if (count > 7) {
                    color = mc::kNone;
                } else if (count > 5) {
                    brightness = mc::kNormal;
                } else if (count > 3) {
                    brightness = mc::kLow;
                } else if (count > 1) {
                    brightness = mc::kLow;
                }
            } else if (count > 0) {
                color = mc::kBrown;
                brightness = count > 3 ? mc::kNormal : mc::kLowest;
            }
            if (color != mc::kNone) map.colors.set(static_cast<usize>(mx + mz * 128), mc::packed(color, brightness));  // setColor
        }
    }
    map.unsaved = true;
}

u32 ceiling_color(i32 x, i32 z) {
    static const u32 kDirt = world::map_color(gen::block::kDirt), kStone = world::map_color(gen::block::kStone);
    u32 noise = static_cast<u32>(x) + static_cast<u32>(z) * 231871u;  // (ints that wrap)
    noise = noise * noise * 31287121u + noise * 11u;
    return (noise >> 20 & 1) == 0 ? kDirt : kStone;
}

void map_draw(MapData& map, MapData::Holder& holder, const world::Dimension& world, bool ceiling, double px, double pz,
              std::vector<u32>& passed) {
    namespace mc = map_color;
    const i32 scale = 1 << map.scale;
    const i32 center_x = map.center_x, center_z = map.center_z;
    const i32 img_x = static_cast<i32>(std::floor(px - static_cast<double>(center_x))) / scale + 64;
    const i32 img_y = static_cast<i32>(std::floor(pz - static_cast<double>(center_z))) / scale + 64;
    const i32 radius = 128 / scale / (ceiling ? 2 : 1);
    const i32 min_y = world.min_y();
    const u32 sections = world.sections();
    static constexpr world::BlockState kBedrock = gen::block::kBedrock;
    ++holder.step;
    bool consecutive = false;
    for (i32 x = img_x - radius + 1; x < img_x + radius; ++x) {
        if ((x & 15) != (holder.step & 15) && !consecutive) continue;
        consecutive = false;
        // "data.checkBanners(level, blockPos.getX(), blockPos.getZ())", of every block of every point below: which banners those
        // will meet is asked of the banners, once a column of the map. (Under a ceiling no block is looked at.)
        if (UNLIKELY(!map.banners.empty()) && !ceiling && x >= 0 && x < 128) {
            for (u32 i = 0; i < map.banners.size(); ++i) {
                const MapData::Banner& b = map.banners[i];
                if (((b.x >> map.scale) - center_x / scale + 64) != x) continue;
                const i32 y = (b.z >> map.scale) - center_z / scale + 64;
                if (y >= std::max(-1, img_y - radius - 1) && y < std::min(128, img_y + radius) && world.find(b.x >> 4, b.z >> 4))
                    passed.push_back(i);
            }
        }
        double previous_height = 0.0;
        for (i32 y = img_y - radius - 1; y < img_y + radius; ++y) {
            if (x < 0 || y < -1 || x >= 128 || y >= 128) continue;
            const i32 distance = (x - img_x) * (x - img_x) + (y - img_y) * (y - img_y);
            const bool dither = distance > (radius - 2) * (radius - 2);
            const i32 area_x = (center_x / scale + x - 64) * scale, area_z = (center_z / scale + y - 64) * scale;
            // "chunk.isEmpty()" - and vanilla loads one that is not there. (Under a ceiling nothing is asked of it.)
            const world::Chunk* chunk = ceiling ? nullptr : world.find(area_x >> 4, area_z >> 4);
            if (!chunk && !ceiling) continue;
            const auto block = [&](i32 bx, i32 by, i32 bz) {
                const u32 si = static_cast<u32>((by - min_y) >> 4);
                if (si >= sections) return world::kAir;
                return chunk->sections[si].get(
                    world::Section::index(static_cast<u32>(bx & 15), static_cast<u32>(by & 15), static_cast<u32>(bz & 15)));
            };
            // LinkedHashMultiset: how often each colour was met, in the order they were first met
            u8 met[64];
            u16 times[64] = {};
            u32 kinds = 0;
            i32 water_depth = 0;
            double height = 0.0;
            if (ceiling) met[kinds++] = static_cast<u8>(ceiling_color(area_x, area_z)), height = 100.0;
            for (i32 dx = 0; dx < scale && !ceiling; ++dx) {
                for (i32 dz = 0; dz < scale; ++dz) {
                    const i32 bx = area_x + dx, bz = area_z + dz;
                    // "chunk.getHeight(WORLD_SURFACE, x, z) + 1": the first block that is free
                    i32 column = static_cast<i32>(chunk->world_surface_at(static_cast<u32>((bx & 15) + (bz & 15) * 16))) + min_y;
                    world::BlockState state = kBedrock;
                    if (column > min_y) {
                        do {
                            --column;
                            state = block(bx, column, bz);
                        } while (world::map_color(state) == mc::kNone && column > min_y);
                        if (column > min_y && world::fluid_of(state) != 0) {
                            i32 solid = column - 1;
                            world::BlockState below;
                            do {
                                below = block(bx, solid--, bz);
                                ++water_depth;
                            } while (solid > min_y && world::fluid_of(below) != 0);
                            // getCorrectStateForFluidBlock: what holds water under no lid is drawn as water
                            if (!world::face_sturdy(state, world::kUp)) state = world::fluid_block(world::fluid_of(state));
                        }
                    }
                    height += static_cast<double>(column) / static_cast<double>(scale * scale);
                    const u8 color = static_cast<u8>(world::map_color(state));
                    u32 k = 0;
                    while (k < kinds && met[k] != color) ++k;
                    if (k == kinds) met[kinds++] = color;
                    ++times[k];
                }
            }
            water_depth /= scale * scale;
            // Multisets.copyHighestCountFirst: the colour met most, of two the one met first
            u32 best = 0;
            for (u32 k = 1; k < kinds; ++k)
                if (times[k] > times[best]) best = k;
            const u32 color = kinds ? met[best] : mc::kNone;
            u32 brightness;
            if (color == mc::kWater) {
                const double diff = static_cast<double>(water_depth) * 0.1 + static_cast<double>((x + y) & 1) * 0.2;
                brightness = diff < 0.5 ? mc::kHigh : diff > 0.9 ? mc::kLow : mc::kNormal;
            } else {
                const double diff = (height - previous_height) * 4.0 / static_cast<double>(scale + 4) +
                                    (static_cast<double>((x + y) & 1) - 0.5) * 0.4;
                brightness = diff > 0.6 ? mc::kHigh : diff < -0.6 ? mc::kLow : mc::kNormal;
            }
            previous_height = height;
            if (y < 0 || distance >= radius * radius || (dither && ((x + y) & 1) == 0)) continue;
            consecutive |= map.update_color(x, y, mc::packed(color, brightness));
        }
    }
}

// ---------------------------------------------------------------------------- its file

namespace {

constexpr u8 kMapFileVersion = 4;
// The farthest a map's middle is from the world's: somebody was there (30000000 at the most), or a treasure is some thousand
// blocks beyond, and a map is two thousand wide.
constexpr i64 kFarthestCenter = 31'000'000;
constexpr u8 kMapTracks = 1, kMapUnlimited = 2, kMapLocked = 4;
constexpr u8 kMapHasColors = 8, kMapHasFrames = 16;  // (of a file alone)

u8 flags_of(const MapData& map) {
    return static_cast<u8>((map.tracking ? kMapTracks : 0) | (map.unlimited ? kMapUnlimited : 0) | (map.locked ? kMapLocked : 0));
}
void set_flags(MapData& map, u8 flags) {
    map.tracking = flags & kMapTracks, map.unlimited = flags & kMapUnlimited, map.locked = flags & kMapLocked;
}

}  // namespace

void write_map(const MapData& map, u32 dimension, std::vector<u8>& out) {
    const usize head = map.colors.none() ? kMapHead : kMapFileSize;
    usize size = head;
    if (!map.frames.empty()) size += 4 + map.frames.size() * kFrameBytes;
    if (!map.banners.empty()) size += 4;
    for (const MapData::Banner& b : map.banners) size += kBannerBytes + b.name.size();
    out.assign(size + 8, 0);  // (put_*: they may store past what they write)
    out[0] = kMapFileVersion;
    put_be32(&out[1], static_cast<u32>(map.center_x));
    put_be32(&out[5], static_cast<u32>(map.center_z));
    out[9] = map.scale;
    out[10] = static_cast<u8>(flags_of(map) | (map.colors.none() ? 0 : kMapHasColors) | (map.frames.empty() ? 0 : kMapHasFrames));
    out[11] = dimension_in_file(dimension);
    if (!map.colors.none()) map.colors.copy(0, MapColors::kCount, &out[kMapHead]);
    u8* p = out.data() + head;
    if (!map.frames.empty()) {
        p = put_be32(p, static_cast<u32>(map.frames.size()));
        for (const MapData::Frame& f : map.frames)
            for (const i32 v : {f.x, f.y, f.z, f.turned}) p = put_be32(p, static_cast<u32>(v));
    }
    if (!map.banners.empty()) {
        p = put_be32(p, static_cast<u32>(map.banners.size()));
        for (const MapData::Banner& b : map.banners) {
            for (const i32 v : {b.x, b.y, b.z}) p = put_be32(p, static_cast<u32>(v));
            *p++ = b.color;
            p = put_be64(p, b.named);
            p = put_be32(p, static_cast<u32>(b.name.size()));
            p = put_bytes(p, b.name.data(), b.name.size());
        }
    }
    out.resize(size);
}

namespace {

// The frames behind a map's colours, taken off `rest`. False: they are no such.
bool take_frames(std::span<const u8>& rest, std::span<const u8>& frames) {
    if (rest.size() < 4) return false;
    const u32 n = load_be32(rest.data());
    if (n == 0 || n > MapData::kMostTracked + 1 || (rest.size() - 4) / kFrameBytes < n) return false;
    frames = rest.subspan(4, n * kFrameBytes);
    rest = rest.subspan(4 + n * kFrameBytes);
    return true;
}
// Each is on the map again as it was, behind its banners - MapItemSavedData's constructor of a saved one:
// "addDecoration(MapDecorationTypes.FRAME, null, getFrameKey(frame.entityId()), frame.pos().getX(), frame.pos().getZ(),
// frame.rotation(), null)".
void read_frames(std::span<const u8> frames, MapData& map) {
    for (; !frames.empty(); frames = frames.subspan(kFrameBytes)) {
        const u8* p = frames.data();
        const MapData::Frame f{static_cast<i32>(load_be32(p)), static_cast<i32>(load_be32(p + 4)),
                               static_cast<i32>(load_be32(p + 8)), static_cast<i32>(load_be32(p + 12))};
        map.put_frame(f, map_turn(static_cast<double>(f.turned)));
    }
}
// The banners behind a map's colours: put on it again, as MapItemSavedData's constructor of a saved one does -
// "addDecoration(..., null, banner.getId(), banner.pos().getX(), banner.pos().getZ(), 180.0, ...)": at the corner of its block
// and not in its middle, and turned half round on whatever map. False: they are not such.
bool read_banners(std::span<const u8> bytes, MapData& map) {
    if (bytes.empty()) return true;
    Reader r(bytes.data(), bytes.size());
    const u32 n = r.be32();
    if (!r.ok || n == 0 || n > MapData::kMostTracked + 1) return false;
    usize names = 0;
    for (u32 i = 0; i < n; ++i) {
        MapData::Banner b;
        b.x = static_cast<i32>(r.be32()), b.y = static_cast<i32>(r.be32()), b.z = static_cast<i32>(r.be32());
        b.color = r.u8v();
        b.named = r.be64();
        const u32 length = r.be32();
        const std::span<const u8> name = r.bytes(length);
        names += length;
        if (!r.ok || b.color >= MapData::kColors || names > MapData::kMostNames || !map.reaches(b.x, b.z)) return false;
        // (A name is sent to clients as it is: a whole tag, or the file is not what this server wrote.)
        nbt::Doc doc;
        if (length != 0 && doc.parse(name, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        b.name.assign(name.begin(), name.end());
        b.key = MapData::banner_key(b.x, b.y, b.z);
        map.add_decoration(banner_mark(b.color), b.key, b.x, b.z, map_turn(180.0));
        map.banners.push_back(std::move(b));
    }
    return r.done();
}

}  // namespace

u32 map_dimension(std::span<const u8> head) {
    if (head.size() < kMapHead || head[0] == 0 || head[0] > kMapFileVersion || head[9] > 4) return kNoDimension;
    return head[0] == 1 ? kOverworldDimension : dimension_from_file(head[11]);
}

bool read_map(std::span<const u8> file, MapData& map) {
    if (map_dimension(file) == kNoDimension) return false;
    std::span<const u8> colors = file.subspan(file[0] == 1 ? kMapHead - 1 : kMapHead), frames, banners;
    if (file[0] >= 4) {
        const usize n = file[10] & kMapHasColors ? MapColors::kCount : 0;
        if (colors.size() < n) return false;
        banners = colors.subspan(n), colors = colors.first(n);
        if ((file[10] & kMapHasFrames) && !take_frames(banners, frames)) return false;
    } else if (colors.size() != MapColors::kCount && !(colors.empty() && file[0] == 3)) {
        return false;
    }
    map.center_x = static_cast<i32>(load_be32(&file[1]));
    map.center_z = static_cast<i32>(load_be32(&file[5]));
    if (std::abs(i64{map.center_x}) > kFarthestCenter || std::abs(i64{map.center_z}) > kFarthestCenter) return false;
    map.scale = file[9];
    set_flags(map, file[10]);
    // (Up to version 2 a map that nothing was drawn on was written with all its colours, too.)
    if (std::any_of(colors.begin(), colors.end(), [](u8 color) { return color != 0; }))
        std::copy(colors.begin(), colors.end(), map.colors.all());
    if (!read_banners(banners, map)) return false;
    read_frames(frames, map);
    map.unsaved = false;
    return true;
}

// ---------------------------------------------------------------------------- the game's maps

// MapItem.getSavedData(stack, level): the number of the map the stack names (its MAP_ID) - if the
// world has a map of that number; else -1.
i32 Game::map_id_of(const ItemStack& stack) const {
    if (LIKELY(!stack.has_patch())) return -1;
    const item::Patches::Found id = item::patches().find(stack.patch(), item::component::kMapId);
    if (id.state != item::Patches::State::kSet) return -1;
    u32 map = 0;
    get_varint_slow(id.value.data(), id.value.data() + id.value.size(), map);
    // (A copy of another dimension's map is none of this game's: it is shown to who carries it - hold_map -
    // and nothing else is made of it here.)
    return map < maps_.size() && maps_[map] && !maps_[map]->foreign ? static_cast<i32>(map) : -1;
}

// The number a stack names, whether this game has such a map or not; -1: none.
static i32 map_number_of(const ItemStack& stack) {
    if (LIKELY(!stack.has_patch())) return -1;
    const item::Patches::Found id = item::patches().find(stack.patch(), item::component::kMapId);
    if (id.state != item::Patches::State::kSet) return -1;
    u32 map = 0;
    get_varint_slow(id.value.data(), id.value.data() + id.value.size(), map);
    return map <= 0x7FFFFFFFu ? static_cast<i32>(map) : -1;
}
i32 Game::framed_map_of(const ItemStack& stack) { return map_number_of(stack); }  // ItemFrame.getFramedMapId

// MapItem.applyNewSavedData: a map of the square of the world that holds (x, z) at that scale -
// MapItemSavedData.createFresh - under the next number (MapIndex.getNextMapId: from 0).
u32 Game::new_map(i32 x, i32 z, u32 scale) {
    const u32 id = Shared::Held(shared_).next_map();  // (the server's count: no two dimensions make one number)
    // (The first map of this game's: the others look at what their players carry from now on - tick_maps.)
    if (!maps_told_) {
        maps_told_ = true;
        Note note;
        note.kind = Note::kMapWatch;
        note.map = id;
        send_note(note, {});
    }
    if (maps_.size() <= id) maps_.resize(id + 1);
    maps_[id] = std::make_unique<MapData>();
    MapData& map = *maps_[id];
    map.center_x = worldgen::map_center(x, static_cast<i32>(scale));
    map.center_z = worldgen::map_center(z, static_cast<i32>(scale));
    map.scale = static_cast<u8>(scale);
    return id;
}

// The stack that names map `id` (MapItem.create: a filled map with a MAP_ID).
static ItemStack map_stack(u32 id, item::PatchId base = 0) {
    item::PatchBuilder patch(base);
    patch.erase(item::component::kMapPostProcessing);
    u8 number[16];  // (put_varint stores eight bytes, whatever the number's length)
    patch.set(item::component::kMapId, {number, static_cast<usize>(put_varint(number, id) - number)});
    item::PatchId made = 0;
    return patch.build(made) == item::Verdict::kOk ? ItemStack(gen::item::kFilledMap, 1, made) : ItemStack();
}

// EmptyMapItem.use: one empty map less, and a map of where its holder stands - a block a point, its holder on
// it while it is within the map ("MapItem.create(level, x, z, 0, true, false)") - in the hand that is empty now,
// else among what the holder carries, else at its feet.
Game::Used Game::use_empty_map(u32 pi, u32 hand) {
    Player& p = players_[pi];
    if (!p.maps_made.take(tick_, MapThrottle::kPlayer)) {
        LOG_DEBUG("%s was making maps too fast, ignoring", p.name.c_str());
        return Used::kFail;
    }
    consume(pi, hand);
    award_stat(pi, stat::used(gen::item::kMap));
    entity_sound(ents_.slot[pi], gen::sound::kUiCartographyTableTakeResult, cb::Sound::kSourcePlayers, 1.0f, 1.0f);
    const u32 id = new_map(static_cast<i32>(std::floor(ents_.x[pi])), static_cast<i32>(std::floor(ents_.z[pi])), 0);
    maps_[id]->unlimited = false;
    ItemStack map = map_stack(id);
    ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty()) {  // "SUCCESS.heldItemTransformedTo(map)"
        held = std::move(map);
    } else if (ItemStack copy = map; !p.menu.inv.add(-1, copy, p.instabuild())) {
        drop(pi, std::move(map), false, false);
    }
    touch_inventory(pi);
    return Used::kSuccess;
}

// MapItem.getSavedData(stack, level), for a cartography table: what it asks of the map a stack names.
bool Game::map_facts(const ItemStack& stack, u8& scale, bool& locked) const {
    const i32 id = map_id_of(stack);
    if (id < 0) return false;
    scale = maps_[static_cast<u32>(id)]->scale;
    locked = maps_[static_cast<u32>(id)]->locked;
    return true;
}

// Whether a stack that was made becomes another map (below): it is marked to, and there is the map it names.
bool Game::makes_map(const ItemStack& stack) const {
    return !stack.empty() && stack.info().kind == gen::item_kind::kMap && stack.has_patch() &&
           item::patches().find(stack.patch(), item::component::kMapPostProcessing).state == item::Patches::State::kSet &&
           map_id_of(stack) >= 0;
}

// MapItem.onCraftedPostProcess: a map that a cartography table marked (MAP_POST_PROCESSING) becomes what the
// mark says, under the next number - lockMap: MapItemSavedData.locked(), the same map with its colours and its
// marks, which nobody draws on any more; scaleMap: scaled(), a blank map of the square around the old one's
// middle, a size larger. The mark is taken off whether there was a map to make another of or not. `refused`: there is
// not to be another (MapThrottle), and the stack is the map it was.
void Game::map_crafted(ItemStack& stack, bool refused) {
    if (stack.empty() || stack.info().kind != gen::item_kind::kMap || !stack.has_patch()) return;
    const item::Patches::Found mark = item::patches().find(stack.patch(), item::component::kMapPostProcessing);
    if (mark.state != item::Patches::State::kSet) return;
    u32 how = 0;
    get_varint_slow(mark.value.data(), mark.value.data() + mark.value.size(), how);
    const i32 old = map_id_of(stack);
    const u32 count = stack.count();
    if (old < 0 || refused) {
        item::PatchBuilder patch(stack.patch());
        patch.erase(item::component::kMapPostProcessing);
        item::PatchId made = 0;
        if (patch.build(made) == item::Verdict::kOk) stack = ItemStack(stack.item(), count, made);
        return;
    }
    // (new_map may move maps_: what the old one is, is read first)
    const MapData& from = *maps_[static_cast<u32>(old)];
    const i32 x = from.center_x, z = from.center_z;
    const u8 scale = from.scale;
    const bool tracking = from.tracking, unlimited = from.unlimited;
    const u8 shows = from.shows;
    u32 id;
    if (how == 0) {  // MapPostProcessing.LOCK
        id = new_map(x, z, scale);
        MapData& to = *maps_[id];
        const MapData& was = *maps_[static_cast<u32>(old)];
        to.center_x = x, to.center_z = z;
        to.locked = true;
        to.decorations = was.decorations;
        to.banners = was.banners;
        to.colors = was.colors;
    } else {  // SCALE: "createFresh(centerX, centerZ, clamp(scale + 1, 0, 4), ...)"
        id = new_map(x, z, std::min<u32>(scale + 1u, 4));
    }
    maps_[id]->tracking = tracking;
    maps_[id]->unlimited = unlimited;
    maps_[id]->shows = shows;
    ItemStack made = map_stack(id, stack.patch());
    if (!made.empty()) {
        made.set_count(count);
        stack = std::move(made);
    }
}

bool Game::menu_map_facts(void* game, const ItemStack& map, u8& scale, bool& locked) {
    return static_cast<Game*>(game)->map_facts(map, scale, locked);
}
// (What was laid in for it is gone by now: a player that has made more maps than a client can is out of paper, too.)
void Game::menu_crafted(void* game, ItemStack& stack) {
    Game& g = *static_cast<Game*>(game);
    MapThrottle& made = g.players_[g.menu_world_.player].maps_made;
    g.map_crafted(stack, g.makes_map(stack) && !made.take(g.tick_, MapThrottle::kPlayer));
}

// What the world's directory has of maps (<dir>/maps/<id>.bin: read_map). Read when the server starts; a file that is not
// a map's is passed over, and so is a map of another dimension: a map is the game's whose world it
// shows (docs/conventions/dimensions.md, "Who owns what").
void Game::load_maps() {
    if (info_.dir.empty()) return;
    const i32 last_map = shared_.last_map();
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(info_.dir) / "maps";
    if (info_.writes) std::filesystem::create_directories(dir, ec);
    std::vector<u8> bytes(kLargestMapFile + 1);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.ends_with(".bin") || name.size() > 14) continue;
        i64 id = 0;
        bool digits = name.size() > 4;
        for (usize i = 0; i + 4 < name.size(); ++i) {
            digits &= name[i] >= '0' && name[i] <= '9';
            id = id * 10 + (name[i] - '0');
        }
        if (!digits || id > last_map) continue;  // (a number the world has not given out)
        std::FILE* f = std::fopen(entry.path().string().c_str(), "rb");
        if (!f) continue;
        // (Its head says whose it is: the rest of another dimension's map is that one's game's to read.)
        usize n = std::fread(bytes.data(), 1, kMapHead, f);
        // (One of a dimension that the server leaves out is the overworld's to keep: MapData::shows.)
        const u32 whose = map_dimension({bytes.data(), n});
        const bool left_out = dimension_ == kOverworldDimension && whose != kNoDimension && !there_.has(whose);
        if (whose == dimension_ || left_out) n += std::fread(bytes.data() + n, 1, bytes.size() - n, f);
        std::fclose(f);
        if (whose != dimension_ && whose != kNoDimension && !left_out) {
            maps_elsewhere_ = true;  // (its players may carry one: tick_maps)
            continue;
        }
        auto map = std::make_unique<MapData>();
        if (!read_map({bytes.data(), n}, *map)) {
            // (Every game reads the directory: of a file that is nobody's the overworld's says so, once.)
            if (whose == dimension_ || dimension_ == kOverworldDimension)
                LOG_WARN("%s is not a map this server wrote: it is left alone", entry.path().string().c_str());
            continue;
        }
        maps_told_ = true;
        if (UNLIKELY(left_out)) map->shows = static_cast<u8>(whose);
        const usize at = static_cast<usize>(id);
        if (maps_.size() <= at) maps_.resize(at + 1);
        maps_[at] = std::move(map);
    }
}

// The maps that changed since they were written, to their files (through a worker: server/save/files.hpp).
void Game::save_maps() {
    if (!keeps_world()) return;
    std::vector<u8> bytes;
    for (u32 id = 0; id < maps_.size(); ++id) {
        MapData* map = maps_[id].get();
        if (!map || !map->unsaved || map->foreign) continue;
        write_map(*map, map->shows == MapData::kHere ? dimension_ : map->shows, bytes);
        files_.write(info_.dir + "/maps/" + std::to_string(id) + ".bin", bytes);
        map->unsaved = false;
    }
}

// The row of a player that holds a map; kNone: it is not here any more.
u32 Game::row_of(MapData::Holder& h) const {
    if (LIKELY(h.row < players_.size() && players_[h.row].uuid == h.who)) return h.row;
    for (u32 i = 0; i < players_.size(); ++i)
        if (players_[i].uuid == h.who) return h.row = i;
    return kNone;
}

// MapItemSavedData.getHoldingPlayer: `pi` carries map `id`, which is in slot `slot` - this game's, or a copy of another
// dimension's, which is asked for when somebody here is the first to. Null: it does not begin to yet (MapThrottle::kCarry).
MapData::Holder* Game::hold_map(u32 pi, u32 slot, u32 id) {
    Player& p = players_[pi];
    MapData* map = id < maps_.size() ? maps_[id].get() : nullptr;
    MapData::Holder* h = map ? map->find_holder(p.uuid, p.map_at[slot]) : nullptr;
    if (UNLIKELY(!h)) {
        if (!p.maps_carried.take(tick_, MapThrottle::kCarry, MapThrottle::kCarryLimit)) return nullptr;
        if (!map) {
            if (maps_.size() <= id) maps_.resize(id + 1);
            maps_[id] = std::make_unique<MapData>();
            map = maps_[id].get();
            map->foreign = true;
            copies_.push_back(id);
        }
        h = &map->holder(p.uuid, p.name, p.listed_ns);
        copies_changed_ |= map->foreign;
    }
    p.map_at[slot] = static_cast<u16>(h - map->carried_by.data());
    h->ticked = tick_;
    return h;
}

// calculateRotation, of whatever is on this dimension's maps.
i8 Game::map_rotation(double yrot) const { return dimension_ == kNetherDimension ? map_spin(time_) : map_turn(yrot); }

// Entity.isRemoved, of a player: it is in no level - it died a second ago, or watches the credits - until it is back as
// another ServerPlayer. It ticks nothing of what it has, and holds no map. (One that is on its way to another dimension in
// this loop is there already, in vanilla.)
bool Game::is_removed(u32 pi) {
    if (LIKELY(!(ents_.flags[pi] & entity::flag::kGone))) return false;
    const Departure* d = departure_of(pi);
    return !d || d->arrival.comes_back();
}

// MapItemSavedData.tickCarriedBy, of map `id`, which `pi` has among its stacks: who carries it is on it. `own`: it is.
// `hides`: hides_from_maps(pi).
void Game::carry_map(u32 pi, MapData::Holder& own, const ItemStack& stack, u32 id, bool hides) {
    MapData& map = *maps_[id];
    if (UNLIKELY(!map.listed)) {
        map.listed = true;
        carried_maps_.push_back(id);
    }
    // "if (otherPlayer.level().dimension() == this.dimension && this.trackingPosition)"
    const auto put_on = [&](MapData::Holder& h, u32 row) {
        if (map.tracking && LIKELY(map.shows == MapData::kHere))
            map.add_decoration(player_mark(), h.key, ents_.x[row], ents_.z[row],
                               map_rotation(static_cast<double>(ents_.yaw[row])), &h.mark);
    };
    // hasMapInvisibilityItemEquipped: who wears what hides one from maps is on this one in its own turn and in no other's
    const u64 key = own.key;
    MapData::Look& look = map.look;
    // Vanilla looks at everybody who carries the map for every stack of it that ticks: a map that all of a server carries
    // is as many looks as there are players, squared, in every tick. What one look found the next finds, in the same loop:
    // only the player whose turn it is has done anything since, and whoever has begun to carry the map in this loop has
    // had its turn. (One that dies in its turn is missed a tick later.)
    if (look.tick == tick_) {
        if (hides) look.hide(key);
        if (look.shown != 0 && look.shown != key)
            map.remove_decoration(look.shown);
        else if (look.hides_another(key))
            ++map.marks;  // (removeDecoration is setDecorationsDirty, whether there was one or not)
        look.shown = hides ? key : 0;
        put_on(own, pi);
        return bring_marks(map, stack);
    }
    // "mapMatcher", which asks for a stack of the same item, too: of two kinds of maps with one number - which no table and
    // no recipe makes, only a client that writes its own stacks - each would put the holders of the other off the map with
    // every tick, and everybody be told all of it anew. Here either is the map.
    const auto carries = [&](const Player& p) {
        for (const ItemStack& s : p.menu.inv.items)
            if (map_number_of(s) == static_cast<i32>(id) && s.info().kind == gen::item_kind::kMap) return true;
        return false;
    };
    if (UNLIKELY(!map.absent.empty())) map.look_at_absent(true);
    look = {};
    bool all_there = true;
    for (usize i = 0; i < map.carried_by.size(); ++i) {
        MapData::Holder& h = map.carried_by[i];
        if (h.game != MapData::Holder::kPlayer) continue;  // (a game that watches: map_watched)
        const u64 who = h.key;
        const u32 other = row_of(h);
        if (other == kNone || is_removed(other) || !carries(players_[other])) {
            // (the list is one shorter and the count goes on: who stood behind is looked at next time, as in vanilla)
            map.carried_by.erase(map.carried_by.begin() + static_cast<std::ptrdiff_t>(i));
            map.remove_decoration(who);
            all_there = false;
            continue;
        }
        put_on(h, other);
        if (other == pi ? !hides : !hides_from_maps(other)) continue;
        look.hide(who);
        if (other != pi) map.remove_decoration(who);
    }
    look.shown = hides ? key : 0;
    if (all_there) look.tick = tick_;
    bring_marks(map, stack);
}

// ...and what the stack brought along: its MAP_DECORATIONS that the map does not have yet. Vanilla asks with every tick
// whether the map has them all; but a patch names one map and never changes, and what it brought stays there
// (MapData::remove_decoration): it is read once.
void Game::bring_marks(MapData& map, const ItemStack& stack) {
    if (LIKELY(!item::patches().first_look(stack.patch()))) return;
    const item::Patches::Found marks = item::effective(stack, item::component::kMapDecorations);
    nbt::Doc doc;
    if (marks.state != item::Patches::State::kSet ||
        doc.parse(marks.value, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
        return;
    u32 brought = 0, looked_at = 0;
    for (const MapData::Decoration& d : map.decorations) brought += static_cast<bool>(d.brought);
    for (const nbt::Tag entry : doc.root().entries()) {
        // (No more of one stack are looked at than a map takes of all: some may be of no kind there is, or off the map.)
        if (brought == MapData::kMostBrought || looked_at++ == MapData::kMostBrought) break;
        if (entry.type != nbt::kCompound) continue;
        const nbt::Tag type = entry.get("type"), x = entry.get("x"), z = entry.get("z"), rot = entry.get("rotation");
        const u32 id = type.type == nbt::kString ? map_decoration_type(type.str()) : 0xFFu;
        if (id == 0xFFu) continue;
        const float turned = rot.numeric() ? static_cast<float>(rot.as_double()) : 0.0f;
        brought += map.bring_decoration(id, MapData::key_of(entry.name()), x.numeric() ? x.as_double() : 0.0,
                                        z.numeric() ? z.as_double() : 0.0, map_rotation(static_cast<double>(turned)));
    }
}

// HoldingPlayer.nextUpdatePacket: the colours that changed since the last one, and the marks - the first time they are
// due, and every fifth from there on ("this.dirtyDecorations && this.tick++ % 5 == 0": what the count was before).
void Game::send_map(u32 pi, u32 id, MapData& map, MapData::Holder& holder) {
    cb::MapItemData packet{id, map.scale, map.locked, false, {}, 0, 0, 0, 0, {}};
    u8 patch[MapData::kSide * MapData::kSide];
    if (holder.dirty_data) {
        holder.dirty_data = false;
        const i32 width = holder.max_x + 1 - holder.min_x, height = holder.max_y + 1 - holder.min_y;
        for (i32 y = 0; y < height; ++y)
            map.colors.copy(static_cast<usize>(holder.min_x + (holder.min_y + y) * MapData::kSide), static_cast<usize>(width),
                            &patch[y * width]);
        // (a byte each: all of the map is a width and a height of 128)
        packet.width = static_cast<u8>(width), packet.height = static_cast<u8>(height);
        packet.start_x = static_cast<u8>(holder.min_x), packet.start_y = static_cast<u8>(holder.min_y);
        packet.colors = {patch, static_cast<usize>(width * height)};
    }
    if (map.marks_due(holder) && holder.tick++ % 5 == 0) {
        holder.marks = map.marks;
        map_marks_.clear();  // (all of them: whoever carries it, and what stacks brought - at most kMostBrought)
        u32 near = 0;
        for (const MapData::Decoration& d : map.decorations)
            map_marks_.push_back({d.shown.type, d.shown.x, d.shown.y, d.shown.rot,
                                  LIKELY(map.banners.empty()) ? std::span<const u8>() : map.name_of(d, near)});
        packet.has_decorations = true;
        packet.decorations = map_marks_;
    }
    if (packet.has_decorations || packet.width != 0) send(pi, packet);
}

// MapItem.update; and of the banners it looked at: "if (!expected.equals(MapBanner.fromWorld(level, expected.pos())))" the mark
// is off.
void Game::draw_map(u32 pi, MapData& map, MapData::Holder& holder) {
    map_passed_.clear();
    map_draw(map, holder, world_, dim_type_.has_ceiling, ents_.x[pi], ents_.z[pi], map_passed_);
    if (LIKELY(map_passed_.empty())) return;
    std::sort(map_passed_.begin(), map_passed_.end(), std::greater<>());  // (from the last on: the others stay where they are)
    for (const u32 i : map_passed_)
        if (!banner_stands(map.banners[i])) map.remove_banner(i);
}

// Inventory.tick for the maps among a player's stacks (MapItem.inventoryTick: it is carried, and
// one in a hand is drawn on), then ServerPlayer.doTick's synchronizeSpecialItemUpdates: what each
// map has to say to who carries it.
void Game::tick_maps(u32 pi) {
    if (UNLIKELY(is_removed(pi))) return;  // LivingEntity.tick: "if (!this.isRemoved()) this.aiStep()"
    Player& p = players_[pi];
    const Inventory& inv = p.menu.inv;
    const i32 last_map = shared_.last_map();
    bool any = false, hides = false;
    for (u32 i = 0; i < inv::kSize; ++i) {
        const ItemStack& stack = inv.items[i];
        if (LIKELY(!stack.has_patch())) continue;
        if (stack.info().kind == gen::item_kind::kCompass) tick_compass(pi, p.menu.inv.items[i]);
        if (stack.info().kind != gen::item_kind::kMap) continue;
        // (A stack may name any number - a creative client writes its own. One the server never gave out is no map's, and
        // `maps_` has no place for it.)
        const i32 number = map_number_of(stack);
        if (number < 0 || number > last_map) continue;
        const u32 id = static_cast<u32>(number);
        MapData::Holder* const own = hold_map(pi, i, id);
        if (!own) continue;
        if (!any) hides = hides_from_maps(pi);
        any = true;
        MapData& map = *maps_[id];
        if (map.foreign) {
            if (UNLIKELY(own->hides != hides)) own->hides = hides, copies_changed_ = true;
            continue;
        }
        carry_map(pi, *own, stack, id, hides);
        if (!map.locked && LIKELY(map.shows == MapData::kHere) && (i == inv.selected || i == inv::kOffhand))
            draw_map(pi, map, *map.find_holder(p.uuid, p.map_at[i]));
    }
    if (UNLIKELY(!p.lodestones_sought.empty())) forget_lodestones(p);
    if (!any) return;
    for (u32 i = 0; i < inv::kSize; ++i) {
        const i32 id = map_number_of(inv.items[i]);
        if (id < 0 || static_cast<u32>(id) >= maps_.size() || !maps_[static_cast<u32>(id)]) continue;
        MapData& map = *maps_[static_cast<u32>(id)];
        if (map.foreign && !map.known) continue;  // (nothing has come of it yet)
        if (MapData::Holder* holder = map.find_holder(p.uuid, p.map_at[i])) send_map(pi, static_cast<u32>(id), map, *holder);
    }
}

// ---------------------------------------------------------------------------- a map held where it is not drawn
//
// A map is the game's whose dimension it shows; vanilla has one MapItemSavedData for the server, and whoever
// carries the stack is sent it, in any level (MapItem.inventoryTick: tickCarriedBy always, update only where
// "level.dimension() == data.dimension"). Here the game a holder is in keeps a copy (MapData::foreign) and tells
// the others who of its players carries the map (Note::kMapWatch); the game that owns it sends what changes
// on it from then on (Note::kMapPart), as it would tell a holder.

// Whoever of this game's players held a map and has not carried it in this loop, which was before this (tick_players), does no
// more. Of a copy that is for the map's own game to know (MapData::hear_word). Of a map of this game's nobody says so unless
// somebody carries it - here, who sees that by itself (carry_map), or in another dimension, which is when this is asked:
// tickCarriedBy, whichever level it is in, drops "if (otherPlayer.isRemoved() || !otherPlayer.getInventory()
// .contains(mapMatcher))".
bool Game::drop_stale_holders(u32 id) {
    MapData& map = *maps_[id];
    bool any = false;
    for (usize i = map.carried_by.size(); i-- > 0;) {
        if (map.carried_by[i].game != MapData::Holder::kPlayer || map.carried_by[i].ticked == tick_) continue;
        const u64 key = map.carried_by[i].key;
        map.carried_by.erase(map.carried_by.begin() + static_cast<std::ptrdiff_t>(i));
        if (!map.foreign) map.remove_decoration(key);
        any = true;
    }
    return any;
}

// Who carries the copies, told to the maps' own games where that changed. A copy that nobody carries any more is let go
// of: there are as many as this game's players have different maps of other dimensions among their stacks.
void Game::tend_copies() {
    const bool again = tick_ % 100 == 0;
    for (const u32 id : copies_) {
        copies_changed_ |= drop_stale_holders(id);
        copies_changed_ |= again && !maps_[id]->known;
    }
    for (u32 waits = copies_wait_; UNLIKELY(waits != 0); waits &= waits - 1)
        copies_changed_ |= !game_stands(static_cast<u32>(std::countr_zero(waits)));
    if (!copies_changed_) return;
    copies_changed_ = false;
    copies_wait_ = 0;
    usize kept = 0;
    for (const u32 id : copies_) {
        MapData& map = *maps_[id];
        if (map.has_word(again)) {
            // Whose a map is this game knows when something has come of it; until then all the others are asked, and again
            // every hundredth tick: of what is said to all of them the hub keeps nothing for a game that stands
            // (Hub::pass_on). To one that it knows, and that stands, it is said when that ticks again.
            if (map.known && game_stands(map.owner)) {
                copies_wait_ |= 1u << map.owner;
                copies_[kept++] = id;
                continue;
            }
            const std::vector<MapData::Said> word = map.take_word();
            Note note;
            note.kind = Note::kMapWatch;
            note.map = id;
            note.whole = !map.known;
            if (map.known) note.to = map.owner;
            send_note(note, {reinterpret_cast<const u8*>(word.data()), word.size() * sizeof(MapData::Said)});
        }
        if (map.carried_by.empty())
            maps_[id].reset();
        else
            copies_[kept++] = id;
    }
    copies_.resize(kept);
}

// Another game says who of its players carries a map (Note::kMapWatch). One of this game's: that game is told what changes
// on it from now on (tend_watched), and this one knows who else looks at it (MapData::hear_word).
void Game::map_watched(const Note& note, std::span<const u8> tail) {
    maps_elsewhere_ = true;  // (the others have maps: this game's players may carry one)
    if (note.map >= maps_.size() || !maps_[note.map] || maps_[note.map]->foreign) return;
    std::vector<MapData::Said> said(tail.size() / sizeof(MapData::Said));
    copy_bytes(said.data(), tail.data(), said.size() * sizeof(MapData::Said));
    maps_[note.map]->hear_word(note.from, said, note.whole, tick_);
    tend_map(note.map);
}

// A map of this game's that somebody carries elsewhere, or has just taken there: looked after with every loop's end.
void Game::tend_map(u32 id) {
    if (maps_[id]->tended() && std::find(watched_.begin(), watched_.end(), id) == watched_.end()) watched_.push_back(id);
}

// What changed on the maps other games watch, to each of them: the colours of the rectangle that changed and -
// where they changed - the marks, as HoldingPlayer.nextUpdatePacket would say them (every time, not every fifth:
// the game that is told paces its own holders). And who left with a map and was not heard of from where it went is waited
// for no longer.
void Game::tend_watched() {
    for (usize i = watched_.size(); i-- > 0;) {
        const u32 id = watched_[i];
        MapData& map = *maps_[id];
        map.stop_waiting(tick_);
        if (map.carried_elsewhere()) drop_stale_holders(id);
        // Who wears what hides it and had the last turn here is on the map, for itself: whoever carries it elsewhere has looked
        // since, in vanilla, and does not see it.
        const u64 hidden = map.look.shown != 0 && map.holds(map.look.shown) ? map.look.shown : 0;
        if (UNLIKELY(hidden != map.left_out)) {
            map.left_out = hidden;
            for (MapData::Holder& h : map.carried_by)
                if (h.game != MapData::Holder::kPlayer) h.marks = 0;
        }
        for (MapData::Holder& h : map.carried_by) {
            if (!h.watches() || !(h.dirty_data || map.marks_due(h))) continue;
            if (UNLIKELY(game_stands(h.game))) continue;  // (it is told in one piece when it ticks again)
            MapPart part;
            part.center_x = map.center_x, part.center_z = map.center_z;
            part.scale = map.scale;
            part.flags = flags_of(map);
            std::vector<u8> tail(sizeof part);
            if (h.dirty_data) {
                h.dirty_data = false;
                part.x = static_cast<u8>(h.min_x), part.y = static_cast<u8>(h.min_y);
                part.width = static_cast<u16>(h.max_x + 1 - h.min_x), part.height = static_cast<u16>(h.max_y + 1 - h.min_y);
                part.blank = map.colors.none();
                if (!part.blank) tail.resize(sizeof part + static_cast<usize>(part.width) * part.height);
                for (i32 y = 0; y < part.height && !part.blank; ++y)
                    map.colors.copy(static_cast<usize>(h.min_x + (h.min_y + y) * MapData::kSide), part.width,
                                    &tail[sizeof part + static_cast<usize>(y) * part.width]);
            }
            if (map.marks_due(h)) put_marks(map, h, hidden, part, tail);
            std::memcpy(tail.data(), &part, sizeof part);
            Note note;
            note.kind = Note::kMapPart;
            note.to = h.game;
            note.map = id;
            send_note(note, tail);
        }
        if (map.tended()) continue;
        watched_[i] = watched_.back();
        watched_.pop_back();
    }
}

// What the game that owns a map says of it (Note::kMapPart): the copy is that, and who carries it here is told
// with its next tick - HoldingPlayer.markColorsDirty for the points that changed, setDecorationsDirty.
void Game::map_part(const Note& note, std::span<const u8> tail) {
    maps_elsewhere_ = true;
    if (note.map >= maps_.size() || !maps_[note.map]) {
        // (For a copy that was let go of. That was said, and it may be on its way still - or it was lost, while the map's
        // game stood and this one did not know yet whose the map is.)
        Note nobody;
        nobody.kind = Note::kMapWatch;
        nobody.to = note.from;
        nobody.map = note.map;
        return send_note(nobody, {});
    }
    MapPart part;
    if (!maps_[note.map]->foreign || tail.size() < sizeof part) return;
    std::memcpy(&part, tail.data(), sizeof part);
    MapData& map = *maps_[note.map];
    usize at = sizeof part;
    if (part.x + part.width > MapData::kSide || part.y + part.height > MapData::kSide ||
        (!part.blank && tail.size() - at < static_cast<usize>(part.width) * part.height))
        return;
    // (A piece, for the copy that was here before this one: it was let go of, and somebody carries the map again. What
    // this one was asked for with begins with all of it, and is on its way.)
    if (!map.known && (part.width != MapData::kSide || part.height != MapData::kSide)) return;
    map.center_x = part.center_x, map.center_z = part.center_z;
    map.scale = part.scale;
    set_flags(map, part.flags);
    map.known = true;
    map.owner = note.from;
    for (i32 y = 0; y < part.height; ++y)
        for (i32 x = 0; x < part.width; ++x) map.update_color(part.x + x, part.y + y, part.blank ? u8{0} : tail[at++]);
    take_marks(map, part, tail.subspan(at));
}

// ---------------------------------------------------------------------------- a map used on a banner

namespace {

// Whatever tells a run of bytes from others, eight at a time (none: 0, and nothing else is).
u64 told_apart(std::span<const u8> bytes) {
    if (bytes.empty()) return 0;
    u64 h = 0x9E3779B97F4A7C15ull ^ bytes.size();
    const auto mix = [&](u64 v) {
        h = (h ^ v) * 0xD6E8FEB86659FD93ull;
        h ^= h >> 32;
    };
    usize i = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        u64 v;
        std::memcpy(&v, &bytes[i], sizeof v);
        mix(v);
    }
    u64 rest = 0;
    copy_bytes(&rest, bytes.data() + i, bytes.size() - i);
    mix(rest);
    return h | 1;
}
// Beside a banner may be kept whatever its item had, up to a megabyte. Of one that has more than this the name is not looked for:
// it is another banner than one that has another number of bytes.
constexpr usize kMostReadOfABanner = 16 << 10;

// AbstractBannerBlock.getColor: sixteen blocks that stand and sixteen on walls, in the order of DyeColor (map_test.cpp looks).
u8 banner_color(world::BlockState state) {
    static const u32 standing = world::block_of(gen::block::kWhiteBanner),
                     on_walls = world::block_of(gen::block::kWhiteWallBanner);
    const u32 block = world::block_of(state);
    return static_cast<u8>(block - (block >= on_walls ? on_walls : standing));
}

}  // namespace

// MapBanner.fromWorld: the banner that stands there, its colour and its name. False: none does.
bool Game::banner_at(BlockPos pos, MapData::Banner& out) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!ref || !banner_kind(world::block_info_of(state).kind)) return false;
    out.x = pos.x, out.y = pos.y, out.z = pos.z;
    out.color = banner_color(state);
    const u32 keep = ref->data & kOpaqueBlockEntity ? kNone : gadgets_[ref->data].keep;
    if (keep == kNone) return true;
    const std::vector<u8>& kept = opaque_[keep];
    if (kept.size() > kMostReadOfABanner) {
        out.named = kept.size();
        return true;
    }
    out.seen = told_apart(kept);
    nbt::Doc doc;
    if (const nbt::Tag name = kept_entry(keep, "CustomName", doc)) {
        // (As a client reads a text, and the server wrote it: its type, no name, its payload.)
        const std::span<const u8> payload = name.bytes();
        out.name.push_back(static_cast<u8>(name.type));
        out.name.insert(out.name.end(), payload.begin(), payload.end());
        out.named = told_apart(out.name);
    }
    return true;
}

// ...and whether the one that is there is still the one a map was marked with. Asked with every sixteenth tick of everybody who
// has the map in a hand: what is kept beside it is compared, and read only if it is not what it was.
bool Game::banner_stands(MapData::Banner& banner) const {
    const BlockPos pos{banner.x, banner.y, banner.z};
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!ref || !banner_kind(world::block_info_of(state).kind) || banner_color(state) != banner.color) return false;
    const u32 keep = ref->data & kOpaqueBlockEntity ? kNone : gadgets_[ref->data].keep;
    if (keep == kNone) return banner.named == 0;
    if (banner.seen != 0 && opaque_[keep].size() <= kMostReadOfABanner && told_apart(opaque_[keep]) == banner.seen) return true;
    MapData::Banner now;
    if (!banner_at(pos, now) || !banner.same_as(now)) return false;
    banner.seen = now.seen;
    return true;
}

// MapItem.useOn: of a banner, the mark on the map is put on or taken off (toggleBanner); what is no banner is no business of a
// map's. A stack that names no map does nothing, and an arm swings.
Game::Used Game::use_map(const ItemStack& held, BlockPos pos) {
    MapData::Banner banner;
    if (!world::is(world_.block(pos.x, pos.y, pos.z), world::tag::block::kBanners)) return Used::kPass;
    const i32 number = map_number_of(held);
    if (number < 0 || number > shared_.last_map()) return Used::kSuccess;
    const u32 id = static_cast<u32>(number);
    MapData* const map = id < maps_.size() ? maps_[id].get() : nullptr;
    if (map && (!map->foreign || map->known) && !map->reaches(pos.x, pos.z)) return Used::kFail;
    if (!banner_at(pos, banner)) return Used::kFail;
    if (map && !map->foreign) return map->toggle_banner(std::move(banner), map_rotation(180.0)) ? Used::kSuccess : Used::kFail;
    // Another dimension's: the game whose it is marks it - whatever stands in that dimension at this place, as in vanilla (which
    // finds no such banner there when the map is next drawn on, and takes the mark off). Until it is known whose the map is all
    // are told.
    Note note;
    note.kind = Note::kMapBanner;
    note.map = id;
    if (map && map->known) note.to = map->owner;
    if (banner.name.size() > MapData::kMostNames) banner.name.clear();
    const MapBannerSaid said{banner.named, banner.x, banner.y, banner.z, banner.color};
    std::vector<u8> tail(sizeof said + banner.name.size());
    std::memcpy(tail.data(), &said, sizeof said);
    copy_bytes(tail.data() + sizeof said, banner.name.data(), banner.name.size());
    send_note(note, tail);
    return Used::kSuccess;
}

// ...and it was one of this game's.
void Game::map_banner(const Note& note, std::span<const u8> tail) {
    MapBannerSaid said;
    if (note.map >= maps_.size() || !maps_[note.map] || maps_[note.map]->foreign || tail.size() < sizeof said) return;
    std::memcpy(&said, tail.data(), sizeof said);
    MapData::Banner banner;
    banner.x = said.x, banner.y = said.y, banner.z = said.z;
    banner.color = static_cast<u8>(said.color);
    banner.named = said.named;
    banner.name.assign(tail.begin() + sizeof said, tail.end());
    maps_[note.map]->toggle_banner(std::move(banner), map_rotation(180.0));
}

// ---------------------------------------------------------------------------- a map out of a loot table

struct Game::MapWork {
    proto::BlockPos pos;  // the container
    std::string table;    // ...and what it named when the work began
    i64 seed = 0;
    std::vector<u32> rows;  // the maps the table makes (gen::loot::kMaps), in the order it makes them
    struct Answer {
        bool found = false;
        i32 at[3] = {0, 0, 0};
        std::vector<u8> watery;
    };
    std::vector<Answer> answers;  // where each leads; all of them: `done`
    bool done = false;
    entity::Handle merchant =
        0;               // no container's, but one of what this one sells (server/mobs/merchants.cpp): `pos` is where it is
    bool spill = false;  // the container is gone: what the table makes falls out where it stood
    bool dead = false;   // given up, with a search still out: it goes when that comes back
    // Who clicked, and how: the screen it asked for opens when the container is filled.
    bool has_opener = false;
    Uuid opener;
    u32 hand = 0, face = 0;
};

Game::MapWorkList::MapWorkList() = default;
Game::MapWorkList::~MapWorkList() = default;

Game::MapWork* Game::find_map_work(proto::BlockPos pos) {
    for (const auto& w : map_work_.list)
        if (!w->dead && !w->merchant && w->pos.x == pos.x && w->pos.y == pos.y && w->pos.z == pos.z) return w.get();
    return nullptr;
}

Game::MapWork* Game::begin_map_work(proto::BlockPos pos, std::string_view table, i64 seed, std::vector<u32>&& rows) {
    map_work_.list.push_back(std::make_unique<MapWork>());
    MapWork& work = *map_work_.list.back();
    work.pos = pos;
    work.table = table;
    work.seed = seed;
    work.rows = std::move(rows);
    locate_for_map(work);
    return &work;
}
// ...and of an offer that is a map: the one it is, looked for from where its merchant stands. What came of it is told to
// merchant_map_found - unless it is given up before (end_merchant_map).
void Game::begin_merchant_map(entity::Handle merchant, proto::BlockPos at, u32 row) {
    map_work_.list.push_back(std::make_unique<MapWork>());
    MapWork& work = *map_work_.list.back();
    work.pos = at;
    work.merchant = merchant;
    work.rows = {row};
    locate_for_map(work);
}
void Game::end_merchant_map(entity::Handle merchant) {
    for (const auto& w : map_work_.list)
        if (!w->dead && w->merchant == merchant) return erase_map_work(w.get());
}
void Game::merchant_map_found(MapWork& work) {
    const u32 row = ents_.resolve(work.merchant);
    Merchant* const m = row == kNone ? nullptr : merchants_.find(ents_.slot[row]);
    if (m) {
        MapWork::Answer& answer = work.answers.front();
        if (work.rows.front() != Merchant::kWritten) {
            m->maps.push_back(
                {work.rows.front(), answer.found, {answer.at[0], answer.at[1], answer.at[2]}, std::move(answer.watery)});
        } else if (m->places && !m->places->all.empty()) {
            Tables::MapPlace& place = m->places->all.back();
            place.done = true, place.found = answer.found, place.watery = std::move(answer.watery);
            std::copy_n(answer.at, 3, place.at);
        }
        m->searching = false;
    }
    erase_map_work(&work);
    if (m) draw_due_offers(ents_.slot[row]);
}
bool Game::same_loot(const MapWork& work, std::string_view table, i64 seed) { return work.table == table && work.seed == seed; }
bool Game::map_work_done(const MapWork& work) { return work.done; }
void Game::spill_map_work(MapWork& work) { work.spill = true; }

void Game::erase_map_work(MapWork* work) {
    if (!work->done && forget_map_searches(*work)) {
        work->dead = true;
        return;
    }
    std::erase_if(map_work_.list, [&](const auto& w) { return w.get() == work; });
}

void Game::wait_for_loot(proto::BlockPos pos, u32 pi, u32 hand, u32 face) {
    MapWork* work = find_map_work(pos);
    if (!work) return Tables::opens_for(*this, pos, pi, hand, face);  // (a data pack's table fills it)
    work->has_opener = true;
    work->opener = players_[pi].uuid;
    work->hand = hand, work->face = face;
}

// The search for the next of the work's maps: ExplorationMapFunction.run up to
// "level.findNearestMapStructure(destination, lootBlockPos, searchRadius, skipKnownStructures)".
void Game::locate_for_map(MapWork& work) {
    if (work.merchant && work.rows.front() == Merchant::kWritten) {  // (a data pack's trade: Tables::sell has said which)
        const u32 row = ents_.resolve(work.merchant);
        return queue_map_search(work, Tables::search_of(*this, merchants_.find(ents_.slot[row])->places->all.back()));
    }
    const gen::loot::Map& map = gen::loot::kMaps[work.rows[work.answers.size()]];
    worldgen::Search search;
    cmd::tag_members("minecraft:worldgen/structure", map.destination, search.wanted);
    search.x = work.pos.x, search.y = work.pos.y, search.z = work.pos.z;  // "BlockPos.containing(lootPos)"
    search.max_radius = map.radius;
    search.zoom = map.zoom;
    search.skip_known = map.skip;
    if (map.skip) known_starts(search);
    queue_map_search(work, std::move(search));
}
void Game::known_starts(worldgen::Search& search) {
    for (const MapStart& s : Shared::Held(shared_).map_starts())
        if (const u32 structure = worldgen::find_structure(s.structure); structure != ~0u)
            search.known.push_back({static_cast<u16>(structure), s.cx, s.cz});
}
void Game::claim_starts(const worldgen::Search& search) {
    if (!search.skip_known) return;
    const auto claim = [&](const worldgen::Search::Claim& c) {
        const std::string name(worldgen::structure_name(c.structure));
        Shared::Held held(shared_);
        for (const MapStart& s : held.map_starts())
            if (worldgen::is_named(name, s.structure) && s.cx == c.cx && s.cz == c.cz) return;
        held.map_starts().push_back({name, c.cx, c.cz});
    };
    if (search.inside) claim(search.here);
    if (search.found) claim(search.start);
}

// A map's search is back. The start it found - and the one the container stands in - are a map's
// from now on (StructureManager.addReference); then the next map's search, or the filling.
void Game::map_located(MapWork& work, worldgen::Search& search) {
    if (work.dead) {
        std::erase_if(map_work_.list, [&](const auto& w) { return w.get() == &work; });
        return;
    }
    claim_starts(search);
    MapWork::Answer answer;
    answer.found = search.found;
    std::copy_n(search.at, 3, answer.at);
    answer.watery = std::move(search.watery);
    work.answers.push_back(std::move(answer));
    if (work.answers.size() < work.rows.size()) return locate_for_map(work);
    work.done = true;
    if (work.merchant) return merchant_map_found(work);
    if (work.spill) {
        ItemStack items[Chest::kSlots];
        fill_loot(work.table, work.seed, loot::Params().middle_of(work.pos), items, &work, nullptr);
        drop_contents(work.pos, items, Chest::kSlots);
        return erase_map_work(&work);
    }
    // The container, if it is still there and still names the table: it is filled, and whoever
    // clicked is shown it - if it is still beside it.
    const proto::BlockPos pos = work.pos;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !chest_kind(world::block_info_of(state).kind) || !has_loot_table(ref->data))
        return erase_map_work(&work);
    const bool has_opener = work.has_opener;
    const Uuid opener = work.opener;
    const u32 hand = work.hand, face = work.face;
    unpack_loot(ref->data);  // (which takes the work with it)
    if (has_opener) open_waited(pos, opener, hand, face);
}

// Who has clicked a container that had to wait, `hand` and `face` as they were: it opens for them, if they are still beside it.
void Game::open_waited(proto::BlockPos pos, Uuid opener, u32 hand, u32 face) {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!(players_[pi].uuid == opener)) continue;
        const double dx = ents_.x[pi] - (pos.x + 0.5), dy = ents_.y[pi] - (pos.y + 0.5), dz = ents_.z[pi] - (pos.z + 0.5);
        if (!players_[pi].dead && dx * dx + dy * dy + dz * dz < 64.0)
            use_block(pi, pos, world_.block(pos.x, pos.y, pos.z), players_[pi].menu.inv.selected_item(), hand, face);
        return;
    }
}

// ExplorationMapFunction.run, from where the place is known: MapItem.applyNewSavedData (a new
// map of the place: it tracks who carries it, without limit), renderBiomePreviewMap, and
// MapItemSavedData.addTargetDecoration - the stack names its map and carries the mark of the place.
ItemStack Game::loot_map(const ItemStack& stack, u32 row, u32 answer, MapWork& work) {
    const MapWork::Answer& found = work.answers[answer];
    if (!found.found) return stack;  // "if (nearestMapStructure == null) return itemStack"
    return found_map(stack, row, found.at, found.watery);
}
ItemStack Game::found_map(const ItemStack& stack, u32 row, const i32 at[3], std::span<const u8> watery) {
    const gen::loot::Map& map = gen::loot::kMaps[row];
    return found_map(stack, map.decoration, map.zoom, at, watery);
}
ItemStack Game::found_map(const ItemStack& stack, u32 decoration, i32 zoom, const i32 at[3], std::span<const u8> watery) {
    const u32 id = new_map(at[0], at[2], zoom);
    if (watery.size() == MapData::kSide * MapData::kSide) {
        // "level.getBiome(pos)", of every point of the map: a chunk that is here says it itself, and that need not be what the
        // generator said - /fillbiome, a world of another version, a pack that is new.
        constexpr i32 kSide = MapData::kSide;
        std::vector<u8> seen(watery.begin(), watery.end());
        const i32 scale = 1 << zoom, first_x = maps_[id]->center_x / scale - kSide / 2,
                  first_z = maps_[id]->center_z / scale - kSide / 2;
        for (i32 row = 0; row < kSide; ++row)
            for (i32 column = 0; column < kSide; ++column) {
                const i32 x = (first_x + column) * scale, z = (first_z + row) * scale;
                if (world_.find(x >> 4, z >> 4))
                    seen[static_cast<usize>(row * kSide + column)] =
                        gen::tag::has(gen::tag::biome::kWaterOnMapOutlines, biome_at(x, sea_level_, z));
            }
        map_preview(seen.data(), *maps_[id]);
    }
    return map_of(stack, id, decoration, at);
}
ItemStack Game::map_of(const ItemStack& stack, u32 id, u32 decoration, const i32 at[3]) {
    item::PatchBuilder patch(stack.patch());
    u8 number[16];  // (put_varint stores eight bytes, whatever the number's length)
    patch.set(item::component::kMapId, {number, static_cast<usize>(put_varint(number, id) - number)});
    // MapDecorations: by the name "+", a mark of the table's kind at the place, turned half round
    base::ByteBuf tag, value;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.begin_compound("+");
    w.put_string("type", gen::static_registry::kMapDecorationTypeNames[decoration]);
    w.put_double("x", static_cast<double>(at[0]));
    w.put_double("z", static_cast<double>(at[2]));
    w.put_float("rotation", 180.0f);
    w.end_compound();
    w.end_compound();
    nbt::Doc doc;
    if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
        item::tag_component(item::component::kMapDecorations, doc.root(), value) == item::Verdict::kOk)
        patch.set(item::component::kMapDecorations, {value.data, value.len});
    item::PatchId made = 0;
    if (patch.build(made) != item::Verdict::kOk) return stack;
    return ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), made));
}

// The player is another from now on - it left, or it died and is made anew (vanilla's ServerPlayer
// is a new object either way, and its client a level that knows no map): whatever map it carried
// has no holder of that name, and the next tick it carries one it is told all of it. (Vanilla takes
// the old holder away when somebody next carries the map; nobody sees the difference.)
// `crossing`: it goes to another dimension as it is, with what it carries, and holds there what it held here: its mark on a
// map of this dimension stays where it is (tickCarriedBy adds one only for who is in the map's dimension, and takes it off
// only when the map is carried no more).
void Game::leave_maps(u32 pi, bool crossing) {
    const Uuid who = players_[pi].uuid;
    if (UNLIKELY(!framed_.empty())) forget_framed(ents_.slot[pi]);
    for (const u32 id : copies_) copies_changed_ |= maps_[id]->leaves(who, crossing, false, tick_);
    const bool hides = crossing && hides_from_maps(pi);
    for (usize i = carried_maps_.size(); i-- > 0;) {
        const u32 id = carried_maps_[i];
        MapData& map = *maps_[id];
        if (map.leaves(who, crossing, hides, tick_)) tend_map(id);
        if (!map.carried_by.empty()) continue;
        map.listed = false;
        carried_maps_[i] = carried_maps_.back();
        carried_maps_.pop_back();
    }
}

// ItemTags.MAP_INVISIBILITY_EQUIPMENT on any slot that is no hand.
bool Game::hides_from_maps(u32 pi) const {
    for (const u32 slot : {inv::kFeet, inv::kLegs, inv::kChest, inv::kHead, inv::kBody, inv::kSaddle}) {
        const ItemStack& worn = players_[pi].menu.inv.items[slot];
        if (!worn.empty() && gen::tag::has(gen::loot::kHidesFromMaps, worn.item())) return true;
    }
    return false;
}

}  // namespace server
