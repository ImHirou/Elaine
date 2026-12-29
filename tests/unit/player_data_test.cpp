// SPDX-License-Identifier: GPL-3.0-or-later
// What is kept of a player: its file's bytes, written out by hand from the layout in
// server/save/player_data.hpp and never by the code under test - and the small files such bytes
// travel in, between the tick thread and the workers.
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>

#include "base/workers.hpp"
#include "entity/store.hpp"
#include "older_bytes.hpp"
#include "proto/wire.hpp"
#include "server/dimensions.hpp"
#include "server/save/files.hpp"
#include "server/save/player_data.hpp"
#include "temp_dir.hpp"

#include PROTO_GEN_ITEMS_HPP

using namespace server;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, proto::put_varint(buf, v)};
}
Bytes be64(u64 v) {
    Bytes out(8);
    for (u32 i = 0; i < 8; ++i) out[i] = static_cast<u8>(v >> (56 - 8 * i));
    return out;
}
Bytes be32(u32 v) { return {static_cast<u8>(v >> 24), static_cast<u8>(v >> 16), static_cast<u8>(v >> 8), static_cast<u8>(v)}; }
Bytes f64(double v) { return be64(std::bit_cast<u64>(v)); }
Bytes f32(float v) { return be32(std::bit_cast<u32>(v)); }

const Bytes kEmpty = vi(0);
Bytes plain(u32 item, u32 count) { return vi(count) + vi(item) + vi(0) + vi(0); }
// A wooden spear that has been used once: one component added (damage, a VarInt), none removed.
const Bytes kUsedSpear = vi(1) + vi(it::kWoodenSpear) + vi(1) + vi(0) + vi(comp::kDamage) + vi(1) + vi(1);

// The head of a file: version, flags, position, rotation, selected slot.
Bytes head(u8 version, u8 flags, double x, double y, double z, float yaw, float pitch, u8 selected) {
    return Bytes{version, flags} + f64(x) + f64(y) + f64(z) + f32(yaw) + f32(pitch) + Bytes{selected};
}
// Since version 2 the game mode and the one before it (+ 1) stand behind the flags.
Bytes head2(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    return Bytes{2, flags, mode, prev} + f64(x) + f64(y) + f64(z) + f32(yaw) + f32(pitch) + Bytes{selected};
}
// Version 3: the same head, and behind the stacks the player's attributes.
Bytes head3(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 3;
    return out;
}
// Version 4: the same again, and behind the attributes what a hit, the water and a fire left of it.
Bytes head4(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 4;
    return out;
}
// Version 5: and behind those its hunger.
Bytes head5(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 5;
    return out;
}
// Version 6: and behind that the hits it has in store, and its effects.
Bytes head6(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 6;
    return out;
}
// Version 7: and behind those how long it has slept, and where it comes back to.
Bytes head7(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 7;
    return out;
}
// Version 8: and behind those its experience and its score.
Bytes head8(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 8;
    return out;
}
// Version 9: and behind those the pearls it has in the air.
Bytes head9(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 9;
    return out;
}
// Version 10: and behind those what its ender chest holds.
Bytes head10(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 10;
    return out;
}
// Version 11: and behind that the seed of its enchanting table.
Bytes head11(u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes out = head2(flags, mode, prev, x, y, z, yaw, pitch, selected);
    out[0] = 11;
    return out;
}
// Version 12: the dimension it is in stands behind the version - and the one its place to come back
// to is in, before that place.
Bytes head12(u8 dimension, u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    return Bytes{12, dimension, flags, mode, prev} + f64(x) + f64(y) + f64(z) + f32(yaw) + f32(pitch) + Bytes{selected};
}
// ...and of the version that says at its end where it died last, behind - since version 21 - what it is on a locator bar, behind
// - since version 20 - its post effects, behind - since version 19 - its tags, behind - since version 18
// - what it did - its statistics, its advancements, the recipes it knows - and which places it keeps for a trigger (where it
// left for the nether, where a blast threw it, from where its fall counts), since version 17 where its bad omen became a raid
// omen, who sits on its shoulders and for how long it has not slept, and since version 16 what it rode - behind how often a
// warden's coming was told it, which stands there since version 15, who hurt it, since version 14, and whether it has seen the
// credits and how long no portal takes it, since version 13.
// The data version whose numbers it has stands behind the dimension, since version 23.
Bytes head23(u8 dimension, u8 flags, u8 mode, u8 prev, double x, double y, double z, float yaw, float pitch, u8 selected) {
    Bytes head = head12(dimension, flags, mode, prev, x, y, z, yaw, pitch, selected);
    head[0] = 23;
    head.insert(head.begin() + 2, {proto::gen::kWorldVersion >> 8, proto::gen::kWorldVersion & 0xFF});
    return head;
}
// A file of this version as one of an older one: without the data version, and what it has by numbers is 26.3's.
Bytes of_version(u8 version, Bytes file) {
    file.erase(file.begin() + 2, file.begin() + 4);
    file[0] = version;
    return file;
}
Bytes be16(u16 v) { return {static_cast<u8>(v >> 8), static_cast<u8>(v)}; }
// health, air, fire, how far it has fallen, how frozen it is
Bytes vitals(float health, i16 air, i16 fire, double fallen, i32 frozen) {
    return f32(health) + be16(static_cast<u16>(air)) + be16(static_cast<u16>(fire)) + f64(fallen) +
           be32(static_cast<u32>(frozen));
}
// food, saturation, exhaustion, the timer
Bytes hunger(i32 level, float saturation, float exhaustion, i32 timer) {
    return be32(static_cast<u32>(level)) + f32(saturation) + f32(exhaustion) + be32(static_cast<u32>(timer));
}
Bytes vl(u64 v) {  // a VarLong
    Bytes out;
    for (; v >= 0x80; v >>= 7) out.push_back(static_cast<u8>(v | 0x80));
    out.push_back(static_cast<u8>(v));
    return out;
}
Bytes chars(std::string_view s) { return {s.begin(), s.end()}; }
Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }
// Attributes as entity::Attributes keeps them (src/entity/attributes.cpp): no flags; gravity (18),
// luck (21) and movement_speed (26) exist; of them luck is not what a player is made with - a
// base of 2.5, and one permanent modifier, probe:x, 0.5, add_multiplied_base (1).
const Bytes kAttributes = Bytes{0} + vl((1ull << 18) | (1ull << 21) | (1ull << 26)) + vi(1) + Bytes{21} + f64(2.5) + vi(1) +
                          str("probe:x") + f64(0.5) + Bytes{1};
// ...and `n` stacks, of which those named are not empty.
Bytes stacks(u32 n, std::initializer_list<std::pair<u32, Bytes>> filled) {
    Bytes out = vi(n);
    for (u32 i = 0; i < n; ++i) {
        const Bytes* stack = &kEmpty;
        for (const auto& [slot, bytes] : filled)
            if (slot == i) stack = &bytes;
        out = out + *stack;
    }
    return out;
}

Bytes written(const PlayerData& d) {
    base::ByteBuf out;
    write_player(out, d);
    return {out.data, out.data + out.len};
}

item::ItemStack stack_of(const Bytes& in) {
    proto::Reader r(in.data(), in.size());
    item::ItemStack s;
    EXPECT_EQ(item::read_untrusted(r, s), item::Verdict::kOk);
    EXPECT_TRUE(r.done());
    return s;
}

Bytes on_disk(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

// ---------------------------------------------------------------------------- the file's bytes

// LivingEntity's FallFlying is a flag beside the other two, and of no version before 14: a file of one of those that has it is
// none, as one of today's with a flag that nobody knows.
TEST(PlayerData, WhoGlidesDoesSoWhenItIsBack) {
    PlayerData d;
    d.glides = true;
    Bytes file = written(d);
    ASSERT_EQ(file[0], 23);
    EXPECT_EQ(file[4], 4);  // (behind the version, the dimension and the data version)
    PlayerData back;
    ASSERT_TRUE(read_player(file, back));
    EXPECT_TRUE(back.glides && !back.on_ground && !back.flying);
    file[4] = 8;
    EXPECT_FALSE(read_player(file, back));
    file[4] = 3;
    ASSERT_TRUE(read_player(file, back));
    EXPECT_TRUE(!back.glides && back.on_ground && back.flying);
    // Version 13 ends where this one says who hurt it: nobody, a byte - and the three numbers of its warnings behind that, what
    // it rode, nothing, another byte, no place of a raid omen, one more, nobody on either shoulder, two more, how long it has
    // been awake, a number, what it did, three times nothing, and that it keeps no place, with no ticks of grace, two more, of
    // no tag, another, no post effects, one more, no icon of its own, one more, and that it never died, the last.
    ASSERT_EQ(file.back(), 0);
    file.resize(file.size() - (3 * 4 + 1 + 1 + 2 + 4 + 3 + 2 + 1 + 1 + 1 + 1));
    ASSERT_EQ(file.back(), 0);
    file.pop_back();
    file = of_version(13, file);
    ASSERT_TRUE(read_player(file, back));
    file[2] = 4;
    EXPECT_FALSE(read_player(file, back));
}

TEST(PlayerData, IsWrittenAsTheLayoutSays) {
    PlayerData d;
    d.x = -12.5;
    d.y = 70.0625;
    d.z = 300.25;
    d.yaw = -135.5f;
    d.pitch = 33.25f;
    d.on_ground = true;
    d.flying = false;
    d.selected = 3;
    d.mode = 3;
    d.prev_mode = 0;
    d.items[0] = item::ItemStack(it::kDirt, 64);
    d.items[inv::kHead] = stack_of(kUsedSpear);
    d.items[inv::kOffhand] = item::ItemStack(it::kStone, 2);
    d.attributes = kAttributes;
    d.health = 7.5f;
    d.air = 120;
    d.fire = -20;
    d.fall_distance = 3.25;
    d.frozen = 40;
    d.food = {17, 2.5f, 3.75f, 42};
    d.absorption = 3.5f;
    // Strength II for a minute over strength I for eight (and that over one that lasts for ever),
    // shown as an effect is; then poison, ambient and with no particles.
    namespace fx = entity::fx;
    entity::Active strength{{1200, static_cast<u8>(fx::kStrength), 1, 6}, {}};
    strength.hidden.push_back({9600, static_cast<u8>(fx::kStrength), 0, 6});
    strength.hidden.push_back({-1, static_cast<u8>(fx::kStrength), 0, 4});
    d.effects.push_back(strength);
    d.effects.push_back({{90, static_cast<u8>(fx::kPoison), 255, 1}, {}});
    // Forty ticks in bed; and it comes back to a place a command said.
    d.sleep_counter = 40;
    d.respawn_set = d.respawn_forced = true;
    d.respawn_pos[0] = -7, d.respawn_pos[1] = 64, d.respawn_pos[2] = 300;
    d.respawn_yaw = -90.5f, d.respawn_pitch = 12.25f;
    // It is in the nether, and comes back to a place in the end.
    d.dimension = 1, d.respawn_dimension = 2;
    // Level 12 and a quarter, 200 points in all - and a score of 260: what it was ever given.
    d.xp_level = 12, d.xp_progress = 0.25f, d.xp_total = 200, d.score = 260;
    // A pearl of its in the air: clear of it, ticked, falling; shown as the pearl it is.
    PlayerData::Pearl pearl;
    pearl.uuid = {0x0102030405060708ull, 0x090A0B0C0D0E0F10ull};
    pearl.pos[0] = 4.5, pearl.pos[1] = 80.25, pearl.pos[2] = -9.75;
    pearl.velocity[0] = 0.5, pearl.velocity[1] = -1.25, pearl.velocity[2] = 0.0;
    pearl.yaw = 90.0f, pearl.pitch = -45.5f;
    pearl.flags = 3;
    pearl.item = item::ItemStack(it::kEnderPearl, 1);
    d.pearls.push_back(pearl);
    // Its ender chest: three stones in the sixth slot, a used spear in the last.
    d.ender[5] = item::ItemStack(it::kStone, 3);
    d.ender[26] = stack_of(kUsedSpear);
    d.enchant_seed = -123456789;  // (XpSeed: an int, any)
    d.seen_credits = true;        // it has been through the end's portal home...
    d.portal_cooldown = 7;        // ...and stood in a portal three ticks ago
    // A player's hit is remembered for sixty ticks more, and what hurt it last did so nine ticks ago. (By their UUIDs: a
    // handle is of this run of the server.)
    d.hurt_by_player = {{0x1112131415161718ull, 0x191A1B1C1D1E1F20ull}, 77, true}, d.hurt_by_player_time = 60;
    d.hurt_by_mob = {{0x2122232425262728ull, 0x292A2B2C2D2E2F30ull}, 78, true}, d.hurt_by_mob_ago = 9;
    d.warnings = {1100, 3, 150};  // a shrieker warned it a third time, fifty ticks ago
    // What it rode: bytes that nobody asks about here (a version, a uuid and records: Game::bring_vehicle reads them) - and
    // more of them than one byte of a VarInt counts.
    d.vehicle.assign(200, 0xA5);
    d.has_raid_omen_at = true, d.raid_omen_at = {-7, 71, 300};  // its bad omen became a raid omen there
    // A parrot on its right shoulder, by all that its tag says here - {id:"minecraft:parrot"} -, and nobody on its left.
    const Bytes parrot = Bytes{10, 8, 0, 2} + Bytes{'i', 'd'} + Bytes{0, 16} + chars("minecraft:parrot") + Bytes{0};
    d.shoulders[1] = parrot;
    d.since_rest = 72001;  // it has not slept for three days
    // What it did, each of the three as its own class writes it - bytes that nobody asks about here -, and nothing of the second.
    d.stats = {1, 2, 3}, d.recipes.assign(130, 0x5A);
    // It is in the nether, and left for it from there; and a charge of wind has just thrown it. (No other blast has.)
    d.left_for_nether.put(-100.5, 65.0, 2402.25), d.impulse.put(1.5, 70.25, -3.0), d.impulse_grace = 37;
    // Its picture goes through two shaders, one of a namespace of somebody's.
    d.post_effects = {"minecraft:invert", "a:b/c"};
    const Bytes shaders = {2,   16,  'm', 'i', 'n', 'e', 'c', 'r', 'a', 'f', 't', ':',
                           'i', 'n', 'v', 'e', 'r', 't', 5,   'a', ':', 'b', '/', 'c'};
    d.tags = {"red", "king_of.hill"};
    d.icon.style = "minecraft:bowtie", d.icon.has_color = true, d.icon.color = -32768;  // a bow tie on a locator bar, in orange
    d.died = true, d.death_dimension = server::kEndDimension, d.death_at = {-7, 71, 300};
    Bytes ender;
    for (u32 i = 0; i < 27; ++i) ender = ender + (i == 5 ? plain(it::kStone, 3) : i == 26 ? kUsedSpear : kEmpty);
    const Bytes pearls = Bytes{1} + be64(0x0102030405060708ull) + be64(0x090A0B0C0D0E0F10ull) + f64(4.5) + f64(80.25) +
                         f64(-9.75) + f64(0.5) + f64(-1.25) + f64(0.0) + f32(90.0f) + f32(-45.5f) + Bytes{3} +
                         plain(it::kEnderPearl, 1);
    const Bytes rest = Bytes{40, 3, 2} + be32(0xFFFFFFF9u) + be32(64) + be32(300) + f32(-90.5f) + f32(12.25f) + be32(12) +
                       f32(0.25f) + be32(200) + be32(260) + pearls + ender + be32(static_cast<u32>(-123456789)) + Bytes{1} +
                       be32(7) + Bytes{3} + be64(0x1112131415161718ull) + be64(0x191A1B1C1D1E1F20ull) + be32(60) +
                       be64(0x2122232425262728ull) + be64(0x292A2B2C2D2E2F30ull) + be32(9) + be32(1100) + be32(3) + be32(150) +
                       Bytes{0xC8, 0x01} + Bytes(200, 0xA5) + Bytes{1} + be32(0xFFFFFFF9u) + be32(71) + be32(300) + Bytes{0} +
                       vi(static_cast<u32>(parrot.size())) + parrot + be32(72001) + Bytes{3, 1, 2, 3} + Bytes{0} +
                       Bytes{0x82, 0x01} + Bytes(130, 0x5A) + Bytes{1 | 4} + f64(-100.5) + f64(65.0) + f64(2402.25) + f64(1.5) +
                       f64(70.25) + f64(-3.0) + Bytes{37} + vi(2) + str("red") + str("king_of.hill") + shaders + Bytes{1 | 2} +
                       vi(16) + chars("minecraft:bowtie") + be32(0xFFFF8000u) + Bytes{1, 2} + be32(0xFFFFFFF9u) + be32(71) +
                       be32(300);

    const Bytes effects = f32(3.5f) + Bytes{2} + Bytes{static_cast<u8>(fx::kStrength), 1, 6} + be32(1200) + Bytes{2} +
                          Bytes{0, 6} + be32(9600) + Bytes{0, 4} + be32(0xFFFFFFFFu) +
                          Bytes{static_cast<u8>(fx::kPoison), 255, 1} + be32(90) + Bytes{0};
    const Bytes expected =
        head23(1, 1, 3, 1, -12.5, 70.0625, 300.25, -135.5f, 33.25f, 3) +
        stacks(inv::kSize, {{0, plain(it::kDirt, 64)}, {inv::kHead, kUsedSpear}, {inv::kOffhand, plain(it::kStone, 2)}}) +
        vi(static_cast<u32>(kAttributes.size())) + kAttributes + vitals(7.5f, 120, -20, 3.25, 40) + hunger(17, 2.5f, 3.75f, 42) +
        effects + rest;
    EXPECT_EQ(written(d), expected);

    PlayerData back;
    ASSERT_TRUE(read_player(expected, back));
    EXPECT_EQ(back.x, d.x);
    EXPECT_EQ(back.y, d.y);
    EXPECT_EQ(back.z, d.z);
    EXPECT_EQ(back.yaw, d.yaw);
    EXPECT_EQ(back.pitch, d.pitch);
    EXPECT_TRUE(back.on_ground);
    EXPECT_FALSE(back.flying);
    EXPECT_EQ(back.selected, 3);
    EXPECT_EQ(back.mode, 3);
    EXPECT_EQ(back.prev_mode, 0);
    for (u32 i = 0; i < inv::kSize; ++i) EXPECT_TRUE(item::matches(back.items[i], d.items[i])) << "slot " << i;
    EXPECT_EQ(back.attributes, kAttributes);
    EXPECT_EQ(back.health, 7.5f);
    EXPECT_EQ(back.air, 120);
    EXPECT_EQ(back.fire, -20);
    EXPECT_EQ(back.fall_distance, 3.25);
    EXPECT_EQ(back.frozen, 40);
    EXPECT_EQ(back.food.level, 17);
    EXPECT_EQ(back.food.saturation, 2.5f);
    EXPECT_EQ(back.food.exhaustion, 3.75f);
    EXPECT_EQ(back.food.timer, 42);
    EXPECT_EQ(back.absorption, 3.5f);
    ASSERT_EQ(back.effects.size(), 2u);
    EXPECT_EQ(back.effects[0].now, strength.now);
    EXPECT_EQ(back.effects[0].hidden, strength.hidden);
    EXPECT_EQ(back.effects[1].now, d.effects[1].now);
    EXPECT_TRUE(back.effects[1].hidden.empty());
    EXPECT_EQ(back.sleep_counter, 40);
    EXPECT_TRUE(back.respawn_set && back.respawn_forced);
    EXPECT_EQ(back.respawn_pos[0], -7);
    EXPECT_EQ(back.respawn_pos[1], 64);
    EXPECT_EQ(back.respawn_pos[2], 300);
    EXPECT_EQ(back.respawn_yaw, -90.5f);
    EXPECT_EQ(back.respawn_pitch, 12.25f);
    EXPECT_EQ(back.dimension, 1);
    EXPECT_EQ(back.respawn_dimension, 2);
    EXPECT_EQ(player_dimension(expected), 1u);
    EXPECT_EQ(back.xp_level, 12);
    EXPECT_EQ(back.xp_progress, 0.25f);
    EXPECT_EQ(back.xp_total, 200);
    EXPECT_EQ(back.score, 260);
    ASSERT_EQ(back.pearls.size(), 1u);
    EXPECT_TRUE(back.pearls[0].uuid == pearl.uuid);
    EXPECT_EQ(back.pearls[0].pos[1], 80.25);
    EXPECT_EQ(back.pearls[0].velocity[1], -1.25);
    EXPECT_EQ(back.pearls[0].pitch, -45.5f);
    EXPECT_EQ(back.pearls[0].flags, 3);
    EXPECT_TRUE(item::matches(back.pearls[0].item, pearl.item));
    for (u32 i = 0; i < 27; ++i) EXPECT_TRUE(item::matches(back.ender[i], d.ender[i])) << "ender slot " << i;
    EXPECT_EQ(back.enchant_seed, -123456789);
    EXPECT_TRUE(back.seen_credits);
    EXPECT_EQ(back.portal_cooldown, 7);
    EXPECT_TRUE(back.hurt_by_player.some && back.hurt_by_player.id == d.hurt_by_player.id && back.hurt_by_player.at == 0);
    EXPECT_EQ(back.hurt_by_player_time, 60);
    EXPECT_TRUE(back.hurt_by_mob.some && back.hurt_by_mob.id == d.hurt_by_mob.id && back.hurt_by_mob.at == 0);
    EXPECT_EQ(back.hurt_by_mob_ago, 9);
    EXPECT_TRUE(back.warnings.since == 1100 && back.warnings.level == 3 && back.warnings.cooldown == 150);
    EXPECT_EQ(back.vehicle, d.vehicle);
    EXPECT_TRUE(back.has_raid_omen_at && back.raid_omen_at == d.raid_omen_at);
    EXPECT_TRUE(back.shoulders[0].empty());
    EXPECT_EQ(back.shoulders[1], parrot);
    EXPECT_EQ(back.since_rest, 72001);
    EXPECT_EQ(back.stats, d.stats);
    EXPECT_TRUE(back.advancements.empty());
    EXPECT_EQ(back.recipes, d.recipes);
    ASSERT_TRUE(back.left_for_nether.set && back.impulse.set);
    EXPECT_TRUE(std::ranges::equal(back.left_for_nether.at, d.left_for_nether.at));
    EXPECT_TRUE(std::ranges::equal(back.impulse.at, d.impulse.at));
    EXPECT_FALSE(back.thrown_at.set);
    EXPECT_EQ(back.impulse_grace, 37);
    EXPECT_EQ(back.post_effects, d.post_effects);
    EXPECT_EQ(back.tags, d.tags);
    EXPECT_EQ(back.icon.style, "minecraft:bowtie");
    EXPECT_TRUE(back.icon.has_color && back.icon.color == -32768);
    EXPECT_TRUE(back.died);
    EXPECT_EQ(back.death_dimension, server::kEndDimension);
    EXPECT_TRUE(back.death_at.x == -7 && back.death_at.y == 71 && back.death_at.z == 300);
    EXPECT_EQ(written(back), expected);

    // A file of version 21 says nothing of where it died, one of version 20 nothing of what it is on a locator bar, one of
    // version 19 nothing of post effects, one of version
    // 18 nothing of its tags, one of version 17 nothing of what it did nor of the places it keeps, one of version 16 nothing of a
    // raid omen's place, of who sits on it and of how long it has been awake, one of version 15 nothing of what it rode, one of
    // the version before that nothing of a warden, one of before that that nobody hurt it, and one before that neither whether it
    // has seen the credits nor of a portal: it has not, and any portal takes it. (The first seven are how far from the end each
    // begins.)
    constexpr usize kAwake = 4, kWarned = 3 * 4, kHurt = 1 + 2 * (16 + 4), kPortal = 1 + 4;
    constexpr usize kPlaces = 1 + 6 * 8 + 1, kTags = 1 + 4 + 13, kDeath = 2 + 3 * 4, kIcon = kDeath + 1 + 1 + 16 + 4;
    const usize kDid = kIcon + shaders.size() + kTags + 4 + 1 + 2 + 130 + kPlaces, kSat = kDid + kAwake + 1 + 1 + parrot.size(),
                kOmen = kSat + 1 + 3 * 4, kRode = kOmen + 2 + 200;
    Bytes before = of_version(21, expected);
    before.resize(before.size() - kDeath);
    ASSERT_TRUE(read_player(before, back));  // (into what was read last: none of that survives)
    EXPECT_FALSE(back.died);
    EXPECT_EQ(back.icon.style, "minecraft:bowtie");
    before = of_version(20, expected);
    before.resize(before.size() - kIcon);
    ASSERT_TRUE(read_player(before, back));  // (into what was read last: none of that survives)
    EXPECT_FALSE(back.icon.has_data());
    EXPECT_EQ(back.post_effects, d.post_effects);
    before = of_version(19, expected);
    before.resize(before.size() - kIcon - shaders.size());
    ASSERT_TRUE(read_player(before, back));
    EXPECT_TRUE(back.post_effects.empty());
    EXPECT_EQ(back.tags, d.tags);
    EXPECT_EQ(back.impulse_grace, 37);
    before = of_version(18, expected);
    before.resize(before.size() - kIcon - shaders.size() - kTags);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_TRUE(back.tags.empty() && back.post_effects.empty());
    EXPECT_EQ(back.impulse_grace, 37);
    before = of_version(17, expected);
    before.resize(before.size() - kDid);
    ASSERT_TRUE(read_player(before, back));  // (into what was read last: none of that survives)
    EXPECT_TRUE(back.stats.empty() && back.advancements.empty() && back.recipes.empty());
    EXPECT_FALSE(back.left_for_nether.set || back.thrown_at.set || back.impulse.set);
    EXPECT_EQ(back.impulse_grace, 0);
    EXPECT_EQ(back.since_rest, 72001);
    before = of_version(16, expected);
    before.resize(before.size() - kOmen);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_FALSE(back.has_raid_omen_at);
    EXPECT_TRUE(back.shoulders[0].empty() && back.shoulders[1].empty());
    EXPECT_EQ(back.since_rest, 0);
    EXPECT_EQ(back.vehicle, d.vehicle);
    before = of_version(15, expected);
    before.resize(before.size() - kRode);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_TRUE(back.vehicle.empty());
    EXPECT_EQ(back.warnings.since, 1100);
    before[0] = 14;
    before.resize(before.size() - kWarned);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_EQ(back.warnings.since | back.warnings.level | back.warnings.cooldown, 0);
    EXPECT_TRUE(back.hurt_by_mob.some);
    before[0] = 13;
    before.resize(before.size() - kHurt);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_FALSE(back.hurt_by_player.some || back.hurt_by_mob.some);
    EXPECT_EQ(back.hurt_by_player_time | back.hurt_by_mob_ago, 0);
    EXPECT_TRUE(back.seen_credits);
    before[0] = 12;
    before.resize(before.size() - kPortal);
    ASSERT_TRUE(read_player(before, back));
    EXPECT_FALSE(back.seen_credits);
    EXPECT_EQ(back.portal_cooldown, 0);
    // What says more than a yes or a no, of somebody else, or a time that is none, is no file.
    const auto refused = [&](usize from_the_end, u8 byte) {
        Bytes wrong = expected;
        wrong[wrong.size() - from_the_end] = byte;
        return !read_player(wrong, back);
    };
    EXPECT_TRUE(refused(kRode + kWarned + kHurt + kPortal, 2));
    EXPECT_TRUE(refused(kRode + kWarned + kHurt + 4, 0x80));
    EXPECT_TRUE(refused(kRode + kWarned + kHurt, 4));
    EXPECT_TRUE(refused(kRode + kWarned + 20 + 4, 0x80));
    EXPECT_FALSE(refused(kRode + kWarned + 4, 0x80)) << "how long ago is any int, as a tag's is";
    for (const usize at : {12u, 8u, 4u}) EXPECT_TRUE(refused(kRode + at, 0x80)) << "NON_NEGATIVE_INT, " << at << " from there";
    EXPECT_TRUE(refused(kRode, 0xC7)) << "a byte behind the last";
    EXPECT_TRUE(refused(kRode, 0xC9)) << "more bytes than there are";
    EXPECT_FALSE(refused(kOmen + 1, 0x5A)) << "whose those are finds out who makes the vehicle";
    EXPECT_TRUE(refused(kOmen, 2)) << "there is a place, or there is none";
    EXPECT_TRUE(refused(kSat + 12, 0x80)) << "a place where nobody can have stood";
    EXPECT_TRUE(refused(kSat + 4, 0x7F)) << "nor there";
    EXPECT_TRUE(refused(kDid + kAwake + parrot.size(), 9)) << "whoever sits there is a compound";
    EXPECT_TRUE(refused(kDid + kAwake + 1, 1)) << "...that ends";
    EXPECT_TRUE(refused(kDid + kAwake + parrot.size() + 1, static_cast<u8>(parrot.size() + 1))) << "a byte behind it";
    EXPECT_TRUE(refused(kDid + kAwake + parrot.size() + 1, static_cast<u8>(parrot.size() - 1))) << "fewer than it is long";
    EXPECT_TRUE(refused(kDid + kAwake, 0x80)) << "awake for less than no time";
    EXPECT_FALSE(refused(kDid + kAwake, 0x7F)) << "...and for as long as an int counts";
    EXPECT_TRUE(refused(kIcon, 4 | 3)) << "something of it that nobody knows";
    EXPECT_TRUE(refused(kDeath + 4 + 16, 'M')) << "a style is an identifier";
    EXPECT_TRUE(refused(kDeath + 4 + 16 + 1, 17)) << "a byte of its colour is none of its style";
    EXPECT_TRUE(refused(kDeath, 2)) << "it died, or it never did";
    EXPECT_TRUE(refused(3 * 4, 0x7F)) << "a place where nobody can have died";
    EXPECT_FALSE(refused(kDeath - 1, 99)) << "...and one of a dimension that the world does not know";
    EXPECT_FALSE(back.died);
    EXPECT_TRUE(refused(kIcon + shaders.size(), 3)) << "more post effects than there are";
    EXPECT_TRUE(refused(kIcon + shaders.size(), 1)) << "fewer";
    EXPECT_TRUE(refused(kIcon + 5, 'A')) << "no identifier";
    EXPECT_FALSE(refused(kIcon + 5, 'z')) << "...and another one";
    Bytes wrong = expected;
    wrong.pop_back();
    EXPECT_FALSE(read_player(wrong, back)) << "cut short";
    wrong = expected;
    wrong.resize(wrong.size() - kIcon - shaders.size() - kTags);
    EXPECT_FALSE(read_player(wrong + vi(1025) + shaders + Bytes{0, 0}, back)) << "more tags than anybody may have";
    EXPECT_FALSE(read_player(wrong + vi(1) + vi(32768) + Bytes(32768, 'a') + shaders + Bytes{0, 0}, back))
        << "one longer than a file holds";
    EXPECT_TRUE(read_player(wrong + vi(1) + vi(32767) + Bytes(32767, 'a') + shaders + Bytes{0, 0}, back));
    // Whatever a player has come to have, what is written of it can be read: what is more than a file takes is left out.
    PlayerData odd = d;
    odd.tags = {std::string(32768, 'b'), std::string(32767, 'c'), "d"};
    odd.pearls.push_back(pearl);
    odd.pearls[0].velocity[1] = 10.5;
    ASSERT_TRUE(read_player(written(odd), back));
    EXPECT_EQ(back.tags, (std::vector<std::string>{std::string(32767, 'c'), "d"}));
    ASSERT_EQ(back.pearls.size(), 1u);
    EXPECT_EQ(back.pearls[0].velocity[1], -1.25);
    odd.tags.assign(1025, "e");
    ASSERT_TRUE(read_player(written(odd), back));
    EXPECT_EQ(back.tags.size(), 1024u);
    // One that nobody hurt says so in a byte - and one that one of the two did, whose hit it was.
    d.hurt_by_player.some = false;
    EXPECT_EQ(written(d).size(), expected.size() - 20);
    ASSERT_TRUE(read_player(written(d), back));
    EXPECT_FALSE(back.hurt_by_player.some);
    EXPECT_TRUE(back.hurt_by_mob.some && back.hurt_by_mob.id == d.hurt_by_mob.id);
    d.hurt_by_mob.some = false;
    EXPECT_EQ(written(d).size(), expected.size() - 40);
}

// A file of before there was more than one dimension says nothing of one: the player is in the
// overworld, and so is its place to come back to. A number that the world has given to no dimension is one that nobody knows: the
// player is read all the same, and comes to the world's spawn - and a place to come back to in such a one is none.
TEST(PlayerData, AnOlderFileIsOfTheOverworld) {
    const Bytes body = stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0) + f32(0.0f) + Bytes{0};
    const Bytes place = be32(1) + be32(64) + be32(2) + f32(0.0f) + f32(0.0f);
    const Bytes after = be32(0) + f32(0.0f) + be32(0) + be32(0) + Bytes{0};
    Bytes chest;
    for (u32 i = 0; i < 27; ++i) chest = chest + kEmpty;
    PlayerData d;
    d.dimension = 2, d.respawn_dimension = 2;  // must not survive the read
    const Bytes old = head11(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + Bytes{0, 1} + place + after + chest + be32(0);
    ASSERT_TRUE(read_player(old, d));
    EXPECT_EQ(d.dimension, 0);
    EXPECT_TRUE(d.respawn_set);
    EXPECT_EQ(d.respawn_dimension, 0);
    EXPECT_EQ(player_dimension(old), 0u);
    const auto now = [&](u8 dimension, u8 respawn_dimension) {
        return head12(dimension, 0, 0, 0, 0, 64, 0, 0, 0, 0) + body + Bytes{0, 1, respawn_dimension} + place + after + chest +
               be32(0);
    };
    ASSERT_TRUE(read_player(now(2, 1), d));
    EXPECT_EQ(d.dimension, 2);
    EXPECT_EQ(d.respawn_dimension, 1);
    EXPECT_EQ(player_dimension(now(2, 1)), 2u);
    ASSERT_TRUE(read_player(now(3, 0), d));
    EXPECT_EQ(d.dimension, server::kNoDimension);
    EXPECT_TRUE(d.respawn_set);
    EXPECT_EQ(d.respawn_dimension, 0);
    EXPECT_EQ(player_dimension(now(3, 0)), server::kNoDimension);
    ASSERT_TRUE(read_player(now(0, 3), d));
    EXPECT_EQ(d.dimension, 0);
    EXPECT_FALSE(d.respawn_set || d.respawn_forced);
    EXPECT_EQ(player_dimension(now(255, 0)), server::kNoDimension);
    EXPECT_EQ(player_dimension(Bytes{12}), 0u);
    EXPECT_EQ(player_dimension(Bytes{server::record::kPlayerVersion + 1, 1}), 0u) << "a version this server does not read";
    EXPECT_EQ(player_dimension({}), 0u);
}

// A file of before the ender chest says nothing of one: it is empty. And what is no stack is no file.
TEST(PlayerData, AnOlderFileHasNoEnderChest) {
    PlayerData d;
    d.ender[3] = item::ItemStack(it::kStone, 1);  // must not survive the read
    const Bytes body = stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0) + f32(0.0f) +
                       Bytes{0} + Bytes{0, 0} + be32(0) + f32(0.0f) + be32(0) + be32(0) + Bytes{0};
    ASSERT_TRUE(read_player(head9(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d));
    for (const item::ItemStack& s : d.ender) EXPECT_TRUE(s.empty());
    Bytes chest;
    for (u32 i = 0; i < 27; ++i) chest = chest + (i == 26 ? plain(older_bytes::item_then(it::kDirt), 7) : kEmpty);
    d.enchant_seed = 5;  // must not survive the read: a file of version 10 says nothing of a seed
    ASSERT_TRUE(read_player(head10(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + chest, d));
    EXPECT_TRUE(item::matches(d.ender[26], item::ItemStack(it::kDirt, 7)));
    EXPECT_EQ(d.enchant_seed, 0);
    ASSERT_TRUE(read_player(head11(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + chest + be32(77), d));
    EXPECT_EQ(d.enchant_seed, 77);
    EXPECT_FALSE(read_player(head11(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + chest, d)) << "a seed cut short";
    EXPECT_FALSE(read_player(head10(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d)) << "cut short";
    EXPECT_FALSE(read_player(head10(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + chest + kEmpty, d)) << "something behind it";
    chest.pop_back();
    EXPECT_FALSE(read_player(head10(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + chest, d)) << "a stack cut short";
}

// A file of before anything flew says nothing of pearls: the player has none in the air. And what is no pearl is
// no file.
TEST(PlayerData, AnOlderFileHasNoPearls) {
    PlayerData d;
    d.pearls.emplace_back();  // must not survive the read
    const Bytes body = stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0) + f32(0.0f) +
                       Bytes{0} + Bytes{0, 0} + be32(0) + f32(0.0f) + be32(0) + be32(0);
    ASSERT_TRUE(read_player(head8(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d));
    EXPECT_TRUE(d.pearls.empty());
    const auto with = [&](const Bytes& tail) { return read_player(head9(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + tail, d); };
    const auto one = [&](double y, double vy, float pitch, u8 flags, const Bytes& stack) {
        return Bytes{1} + be64(1) + be64(2) + f64(0.5) + f64(y) + f64(0.5) + f64(0.0) + f64(vy) + f64(0.0) + f32(0.0f) +
               f32(pitch) + Bytes{flags} + stack;
    };
    EXPECT_TRUE(with(Bytes{0}));
    EXPECT_TRUE(with(one(70.0, -0.5, 10.0f, 7, plain(older_bytes::item_then(it::kEnderPearl), 1))));
    ASSERT_EQ(d.pearls.size(), 1u);
    EXPECT_EQ(d.pearls[0].item.item(), static_cast<u32>(it::kEnderPearl));
    EXPECT_TRUE(with(one(70.0, -0.5, 10.0f, 0, kEmpty))) << "a pearl of nothing is left out";
    EXPECT_TRUE(d.pearls.empty());
    EXPECT_FALSE(with({})) << "cut short";
    EXPECT_FALSE(with(Bytes{1})) << "cut short";
    EXPECT_FALSE(with(Bytes{33})) << "more pearls than a file holds";
    EXPECT_FALSE(with(one(70.0, -0.5, 10.0f, 8, plain(it::kEnderPearl, 1)))) << "a flag there is none of";
    EXPECT_FALSE(with(one(70.0, -11.0, 10.0f, 0, plain(it::kEnderPearl, 1)))) << "faster than anything moves";
    EXPECT_FALSE(with(one(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0f, 0, plain(it::kEnderPearl, 1))));
    EXPECT_FALSE(with(one(70.0, 0.0, std::numeric_limits<float>::infinity(), 0, plain(it::kEnderPearl, 1))));
    EXPECT_FALSE(with(Bytes{0, 0})) << "something behind it";
}

// Which way one was turned. "player.snapTo(spawnPosition, spawnAngle.x, spawnAngle.y)" (PrepareSpawnTask): a player as its file
// has it, after Entity.load. A pearl is what that makes of it: "setRot(getYRot(), getXRot())", without its whole turns.
TEST(PlayerData, APearlLosesItsWholeTurnsAndAPlayerDoesNot) {
    PlayerData d;
    d.yaw = 725.0f;
    PlayerData::Pearl& pearl = d.pearls.emplace_back();
    pearl.yaw = -725.0f;
    pearl.item = item::ItemStack(it::kEnderPearl, 1);
    PlayerData back;
    ASSERT_TRUE(read_player(written(d), back));
    EXPECT_EQ(back.yaw, 725.0f);
    ASSERT_EQ(back.pearls.size(), 1u);
    EXPECT_EQ(back.pearls[0].yaw, -5.0f);
}

// Who is hit by an arrow whose effect is over before it began has that effect until the next tick, and may leave before it:
// what is written then is read again.
TEST(PlayerData, AnEffectOfLessThanNoTimeSpoilsNoFile) {
    namespace fx = entity::fx;
    PlayerData d;
    d.effects.push_back(
        {{-5, static_cast<u8>(fx::kPoison), 1, 0}, {{std::numeric_limits<i32>::min(), static_cast<u8>(fx::kPoison), 0, 0}}});
    PlayerData back;
    ASSERT_TRUE(read_player(written(d), back));
    ASSERT_EQ(back.effects.size(), 1u);
    EXPECT_EQ(back.effects[0].now.duration, -5);
    EXPECT_FALSE(back.effects[0].now.remaining());
    ASSERT_EQ(back.effects[0].hidden.size(), 1u);
    EXPECT_EQ(back.effects[0].hidden[0].duration, std::numeric_limits<i32>::min());
}

// A file of before there was experience says nothing of it: the player has none. And what is no
// experience is no file.
TEST(PlayerData, AnOlderFileHasNoExperience) {
    PlayerData d;
    d.xp_level = 3, d.xp_progress = 0.5f, d.xp_total = 30, d.score = 30;  // must not survive the read
    const Bytes body =
        stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0) + f32(0.0f) + Bytes{0} + Bytes{0, 0};
    ASSERT_TRUE(read_player(head7(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d));
    EXPECT_EQ(d.xp_level, 0);
    EXPECT_EQ(d.xp_progress, 0.0f);
    EXPECT_EQ(d.xp_total, 0);
    EXPECT_EQ(d.score, 0);
    const auto with = [&](const Bytes& tail) { return read_player(head8(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + tail, d); };
    EXPECT_TRUE(with(be32(30) + f32(1.0f) + be32(1395) + be32(0xFFFFFFFFu)));  // (a score is any int: it wraps)
    EXPECT_EQ(d.xp_level, 30);
    EXPECT_EQ(d.score, -1);
    EXPECT_FALSE(with({})) << "cut short";
    EXPECT_FALSE(with(be32(0xFFFFFFFFu) + f32(0.0f) + be32(0) + be32(0))) << "a level below none";
    EXPECT_FALSE(with(be32(0) + f32(0.0f) + be32(0xFFFFFFFFu) + be32(0))) << "less than no experience";
    EXPECT_FALSE(with(be32(0) + f32(1.5f) + be32(0) + be32(0))) << "more of a level than a level";
    EXPECT_FALSE(with(be32(0) + f32(-0.5f) + be32(0) + be32(0)));
    EXPECT_FALSE(with(be32(0) + f32(std::numeric_limits<float>::quiet_NaN()) + be32(0) + be32(0)));
    EXPECT_FALSE(with(be32(0) + f32(0.0f) + be32(0) + be32(0) + Bytes{0})) << "something behind it";
}

// A file of before there were beds says nothing of sleep: the player comes back where a newcomer
// stands. And what is no place to come back to is no file.
TEST(PlayerData, AnOlderFileHasNoPlaceToComeBackTo) {
    PlayerData d;
    d.sleep_counter = 9, d.respawn_set = d.respawn_forced = true;  // must not survive the read
    const Bytes body = stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0) + f32(0.0f) + Bytes{0};
    ASSERT_TRUE(read_player(head6(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d));
    EXPECT_EQ(d.sleep_counter, 0);
    EXPECT_FALSE(d.respawn_set || d.respawn_forced);
    const auto with = [&](const Bytes& tail) { return read_player(head7(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + tail, d); };
    const Bytes place = be32(1) + be32(2) + be32(3);
    EXPECT_TRUE(with(Bytes{0, 0}));
    EXPECT_TRUE(with(Bytes{110, 1} + place + f32(180.0f) + f32(-90.0f)));
    EXPECT_TRUE(d.respawn_set && !d.respawn_forced);
    EXPECT_FALSE(with({})) << "cut short";
    EXPECT_FALSE(with(Bytes{111, 0})) << "more ticks than the counter counts";
    EXPECT_FALSE(with(Bytes{0, 2})) << "forced, and no place";
    EXPECT_FALSE(with(Bytes{0, 4}));
    EXPECT_FALSE(with(Bytes{0, 1} + place + f32(181.0f) + f32(0.0f))) << "a yaw of more than half a turn";
    EXPECT_FALSE(with(Bytes{0, 1} + place + f32(0.0f) + f32(91.0f)));
    EXPECT_FALSE(with(Bytes{0, 1} + place + f32(std::numeric_limits<float>::quiet_NaN()) + f32(0.0f)));
    EXPECT_FALSE(with(Bytes{0, 0, 0})) << "something behind it";
}

// A file of before there were effects says nothing of them: the player has none, and no hits in
// store. And what is no effect is no file.
TEST(PlayerData, AnOlderFileHasNoEffects) {
    namespace fx = entity::fx;
    PlayerData d;
    d.absorption = 4.0f;
    d.effects.push_back({{20, 0, 0, 6}, {}});  // must not survive the read
    const Bytes body = stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + hunger(20, 5.0f, 0.0f, 0);
    ASSERT_TRUE(read_player(head5(0, 0, 0, 0, 64, 0, 0, 0, 0) + body, d));
    EXPECT_EQ(d.absorption, 0.0f);
    EXPECT_TRUE(d.effects.empty());
    const auto with = [&](const Bytes& tail) { return read_player(head6(0, 0, 0, 0, 64, 0, 0, 0, 0) + body + tail, d); };
    const Bytes speed = Bytes{static_cast<u8>(fx::kSpeed), 0, 6} + be32(100) + Bytes{0};
    EXPECT_TRUE(with(f32(0.0f) + Bytes{0}));
    EXPECT_TRUE(with(f32(0.0f) + Bytes{1} + speed));
    EXPECT_EQ(d.effects.size(), 1u);
    EXPECT_FALSE(with({})) << "cut short";
    EXPECT_FALSE(with(f32(-1.0f) + Bytes{0}));
    EXPECT_FALSE(with(f32(std::numeric_limits<float>::quiet_NaN()) + Bytes{0}));
    EXPECT_FALSE(with(f32(0.0f) + Bytes{1})) << "an effect that is not there";
    EXPECT_FALSE(with(f32(0.0f) + Bytes{2} + speed + speed)) << "the same effect twice";
    EXPECT_FALSE(with(f32(0.0f) + Bytes{1} + Bytes{static_cast<u8>(fx::kCount), 0, 6} + be32(100) + Bytes{0}))
        << "no effect of that id";
    EXPECT_FALSE(with(f32(0.0f) + Bytes{1} + Bytes{0, 0, 8} + be32(100) + Bytes{0})) << "a flag there is none of";
    EXPECT_TRUE(with(f32(0.0f) + Bytes{1} + Bytes{0, 0, 6} + be32(0xFFFFFFFEu) + Bytes{0}))
        << "over before it began, and no less a file";
    EXPECT_FALSE(with(f32(0.0f) + Bytes{1} + Bytes{0, 0, 6} + be32(100) + Bytes{17})) << "more under it than a file holds";
    EXPECT_FALSE(with(f32(0.0f) + Bytes{0} + Bytes{0})) << "something behind it";
}

// A file of before there was health says nothing of it: the player has all it may have, as a new
// one. And what is no health is no file.
TEST(PlayerData, AnOlderFileHasNoHealth) {
    PlayerData d;
    d.health = 3.0f, d.air = 7, d.fire = 9, d.fall_distance = 5.0, d.frozen = 2;  // must not survive the read
    ASSERT_TRUE(read_player(head3(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(0), d));
    EXPECT_LT(d.health, 0.0f);
    EXPECT_EQ(d.air, 300);
    EXPECT_EQ(d.fire, 0);
    EXPECT_EQ(d.fall_distance, 0.0);
    EXPECT_EQ(d.frozen, 0);
    const auto with = [&](const Bytes& tail) {
        return read_player(head4(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(0) + tail, d);
    };
    EXPECT_TRUE(with(vitals(0.0f, -20, 0, 0.0, 0))) << "dead, and out of air";
    EXPECT_EQ(d.health, 0.0f);
    EXPECT_EQ(d.air, -20);
    EXPECT_FALSE(with({})) << "cut off before them";
    EXPECT_FALSE(with(vitals(-1.0f, 300, 0, 0.0, 0)));
    EXPECT_FALSE(with(vitals(std::numeric_limits<float>::quiet_NaN(), 300, 0, 0.0, 0)));
    EXPECT_FALSE(with(vitals(2000.0f, 300, 0, 0.0, 0))) << "more than max_health may be";
    EXPECT_FALSE(with(vitals(20.0f, 300, 0, -1.0, 0)));
    EXPECT_FALSE(with(vitals(20.0f, 300, 0, std::numeric_limits<double>::infinity(), 0)));
    EXPECT_FALSE(with(vitals(20.0f, 300, 0, 0.0, -1)));
    EXPECT_FALSE(with(vitals(20.0f, 300, 0, 0.0, 0) + Bytes{0})) << "more behind them";
}

// The attributes of a file are an entity's when they are put on one: the instances that existed,
// the base and the modifier that were its own.
TEST(PlayerData, ItsAttributesAreAnEntitys) {
    entity::Store store{1};
    entity::Store::Moves moved;
    const u32 slot = store.slot[store.create(proto::gen::entity_type::kPlayer, true, Uuid{1, 2}, 0, 0, 0, 0, 0, moved, 0)];
    proto::Reader r(kAttributes.data(), kAttributes.size());
    ASSERT_TRUE(store.attrs.load(slot, r));
    EXPECT_TRUE(r.done());
    namespace attr = entity::attr;
    EXPECT_EQ(store.attrs.touched(slot), (1ull << attr::kGravity) | (1ull << attr::kLuck) | (1ull << attr::kMovementSpeed));
    EXPECT_EQ(store.attrs.base(slot, attr::kLuck), 2.5);
    EXPECT_EQ(store.attrs.value(slot, attr::kLuck), 2.5 + 2.5 * 0.5);
    EXPECT_TRUE(store.attrs.has_modifier(slot, attr::kLuck, "probe:x"));
    EXPECT_EQ(store.attrs.value(slot, attr::kGravity), 0.08);
    base::ByteBuf again;
    store.attrs.save(slot, again);
    EXPECT_EQ(Bytes(again.data, again.data + again.len), kAttributes);
}

TEST(PlayerData, AnOlderFileHasNoAttributes) {
    PlayerData d;
    d.attributes = kAttributes;  // must not survive the read
    ASSERT_TRUE(read_player(head2(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}), d));
    EXPECT_TRUE(d.attributes.empty());
    // ...and one of this version has them, be it none.
    ASSERT_TRUE(read_player(head3(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(0), d));
    EXPECT_TRUE(d.attributes.empty());
    EXPECT_FALSE(read_player(head3(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}), d)) << "cut off before them";
    // Bytes that are no attributes: an attribute nobody has, an operation there is none of, more behind them.
    const auto with = [&](const Bytes& attributes) {
        return read_player(
            head3(0, 1, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(static_cast<u32>(attributes.size())) + attributes, d);
    };
    EXPECT_TRUE(with(kAttributes));
    EXPECT_FALSE(with(Bytes{0} + vl(1ull << 40) + vi(0)));
    EXPECT_FALSE(with(Bytes{2} + vl(0) + vi(0)));
    EXPECT_FALSE(with(Bytes{0} + vl(1ull << 21) + vi(1) + Bytes{21} + f64(1.0) + vi(1) + str("probe:x") + f64(0.5) + Bytes{3}));
    EXPECT_FALSE(with(Bytes{0} + vl(1ull << 21) + vi(1) + Bytes{21} + f64(1.0) + vi(1) + str("Probe:X") + f64(0.5) + Bytes{1}));
    EXPECT_FALSE(with(Bytes{0} + vl(1ull << 21) + vi(1) + Bytes{18} + f64(1.0) + vi(0))) << "an instance that does not exist";
    EXPECT_FALSE(with(kAttributes + Bytes{0}));
    Bytes cut = kAttributes;
    cut.pop_back();
    EXPECT_FALSE(with(cut));
}

TEST(PlayerData, FlagsAndFewerSlots) {
    // Flying, in the air; a file that names only the first two slots leaves the others empty.
    PlayerData d;
    d.items[5] = item::ItemStack(it::kStone, 1);  // must not survive the read
    ASSERT_TRUE(read_player(head(1, 2, 0, 100, 0, 0, -90.0f, 8) + stacks(2, {{1, plain(it::kStone, 7)}}), d));
    EXPECT_FALSE(d.on_ground);
    EXPECT_TRUE(d.flying);
    EXPECT_EQ(d.mode, -1) << "a file of version 1 says no game mode";
    EXPECT_EQ(d.prev_mode, -1);
    EXPECT_EQ(d.selected, 8);
    EXPECT_TRUE(d.items[0].empty());
    EXPECT_EQ(d.items[1].item(), static_cast<u32>(it::kStone));
    EXPECT_EQ(d.items[1].count(), 7u);
    for (u32 i = 2; i < inv::kSize; ++i) EXPECT_TRUE(d.items[i].empty()) << "slot " << i;
    // No slots at all is a player with empty hands.
    EXPECT_TRUE(read_player(head(1, 3, 0, 0, 0, 0, 0, 0) + vi(0), d));
}

// A file of before there was hunger says nothing of it: the player is as full as a new one. And
// what FoodData cannot hold is no file.
TEST(PlayerData, AnOlderFileHasNoHunger) {
    PlayerData d;
    d.food = {3, 0.0f, 9.0f, 70};  // must not survive the read
    ASSERT_TRUE(read_player(head4(0, 0, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0), d));
    EXPECT_EQ(d.health, 12.0f);
    EXPECT_EQ(d.food.level, 20);
    EXPECT_EQ(d.food.saturation, 5.0f);
    EXPECT_EQ(d.food.exhaustion, 0.0f);
    EXPECT_EQ(d.food.timer, 0);
    const auto with = [&](const Bytes& tail) {
        return read_player(head5(0, 0, 0, 0, 64, 0, 0, 0, 0) + stacks(1, {}) + vi(0) + vitals(12.0f, 300, -20, 0.0, 0) + tail, d);
    };
    EXPECT_TRUE(with(hunger(0, 0.0f, 40.0f, 80))) << "starving";
    EXPECT_EQ(d.food.level, 0);
    EXPECT_EQ(d.food.timer, 80);
    EXPECT_FALSE(with({})) << "cut short";
    EXPECT_FALSE(with(hunger(21, 0.0f, 0.0f, 0)));
    EXPECT_FALSE(with(hunger(-1, 0.0f, 0.0f, 0)));
    EXPECT_FALSE(with(hunger(20, 20.5f, 0.0f, 0)));
    EXPECT_FALSE(with(hunger(20, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0)));
    EXPECT_FALSE(with(hunger(20, 5.0f, -1.0f, 0)));
    EXPECT_FALSE(with(hunger(20, 5.0f, 0.0f, 81)));
    EXPECT_FALSE(with(hunger(20, 5.0f, 0.0f, 0) + Bytes{0})) << "something behind it";
}

TEST(PlayerData, WhatIsNotAPlayerIsRefused) {
    PlayerData d;
    const Bytes none = vi(0);
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    EXPECT_TRUE(read_player(head(1, 0, 3.0E7, -2.0E7, -3.0E7, 179.0f, 90.0f, 0) + none, d));  // the edges are places
    EXPECT_FALSE(read_player({}, d));
    EXPECT_FALSE(read_player(head(6, 0, 0, 0, 0, 0, 0, 0) + none, d)) << "a version this server does not know";
    EXPECT_TRUE(read_player(head2(0, 2, 0, 0, 0, 0, 0, 0, 0) + none, d));
    EXPECT_EQ(d.mode, 2);
    EXPECT_EQ(d.prev_mode, -1);
    EXPECT_FALSE(read_player(head2(0, 4, 0, 0, 0, 0, 0, 0, 0) + none, d)) << "there are four game modes";
    EXPECT_FALSE(read_player(head2(0, 0, 5, 0, 0, 0, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(0, 0, 0, 0, 0, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 4, 0, 0, 0, 0, 0, 0) + none, d)) << "a flag this version has not got";
    EXPECT_FALSE(read_player(head(1, 0, nan, 0, 0, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, inf, 0, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 3.0000001E7, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 2.0000001E7, 0, 0, 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, std::numeric_limits<float>::infinity(), 0, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 90.5f, 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, std::nanf(""), 0) + none, d));
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 9) + none, d)) << "the hotbar has nine slots";
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 0) + stacks(inv::kSize + 1, {}), d)) << "more slots than an inventory has";
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 0) + none + Bytes{0}, d)) << "bytes after the end";
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 0), d)) << "cut off before the slots";
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 0) + vi(3) + kEmpty, d)) << "cut off among them";
    // A stack that is no stack: an item nobody has.
    EXPECT_FALSE(read_player(head(1, 0, 0, 0, 0, 0, 0, 0) + vi(1) + plain(0x0FFFFFFF, 1), d));
    Bytes cut = head(1, 0, 0, 0, 0, 0, 0, 0) + vi(1) + kUsedSpear;
    cut.pop_back();
    EXPECT_FALSE(read_player(cut, d));
}

// ---------------------------------------------------------------------------- small files

namespace {
struct Answer {
    u32 calls = 0;
    u64 tag = 0;
    bool found = false;
    Bytes bytes;
    static void take(void* ctx, u64 tag, std::span<const u8> bytes, bool found) {
        auto* a = static_cast<Answer*>(ctx);
        ++a->calls;
        a->tag = tag;
        a->found = found;
        a->bytes.assign(bytes.begin(), bytes.end());
    }
};
}  // namespace

TEST(Files, AreWrittenWholeAndReadBack) {
    for (const u32 threads : {0u, 2u}) {
        for (const bool sync : {false, true}) {
            TempDir dir;
            base::Workers workers(threads);
            Files files(workers, sync);
            const std::string path = dir.path + "/a.bin";

            Answer missing;
            files.read(path, &missing, 7, &Answer::take);
            EXPECT_EQ(files.busy(), 1u);
            files.finish();
            EXPECT_EQ(missing.calls, 1u);
            EXPECT_EQ(missing.tag, 7u);
            EXPECT_FALSE(missing.found);

            const Bytes first{1, 2, 3, 4, 5};
            files.write(path, first);
            files.finish();
            EXPECT_EQ(files.busy(), 0u);
            EXPECT_EQ(on_disk(path), first);
            EXPECT_FALSE(std::filesystem::exists(temporary_name(path)));

            Answer there;
            files.read(path, &there, 8, &Answer::take);
            EXPECT_EQ(there.calls, 0u) << "nothing is in memory any more: the disk is asked";
            files.finish();
            EXPECT_EQ(there.calls, 1u);
            EXPECT_TRUE(there.found);
            EXPECT_EQ(there.bytes, first);

            // An empty file is a file.
            files.write(path, {});
            files.finish();
            Answer empty;
            files.read(path, &empty, 9, &Answer::take);
            files.finish();
            EXPECT_TRUE(empty.found);
            EXPECT_TRUE(empty.bytes.empty());
        }
    }
}

TEST(Files, AFileOnItsWayIsAnsweredFromMemory) {
    for (const u32 threads : {0u, 2u}) {
        TempDir dir;
        base::Workers workers(threads);
        Files files(workers, false);
        const std::string path = dir.path + "/b.bin", other = dir.path + "/c.bin";
        // Three writes of one file before any has come back: the last one is what a reader gets,
        // at once, and what the disk ends up with.
        files.write(path, Bytes{1});
        files.write(other, Bytes{9, 9});
        files.write(path, Bytes{2, 2});
        files.write(path, Bytes{3, 3, 3});
        Answer a;
        files.read(path, &a, 1, &Answer::take);
        EXPECT_EQ(a.calls, 1u);
        EXPECT_TRUE(a.found);
        EXPECT_EQ(a.bytes, (Bytes{3, 3, 3}));
        files.finish();
        EXPECT_EQ(on_disk(path), (Bytes{3, 3, 3}));
        EXPECT_EQ(on_disk(other), (Bytes{9, 9}));
        EXPECT_FALSE(std::filesystem::exists(temporary_name(path)));
    }
}

TEST(Files, AWriteThatCannotBeDoneIsForgotten) {
    TempDir dir;
    base::Workers workers(1);
    Files files(workers, false);
    const std::string path = dir.path + "/no/such/dir/a.bin";
    files.write(path, Bytes{1});
    files.finish();
    EXPECT_FALSE(std::filesystem::exists(path));
    EXPECT_TRUE(files.failed(path));  // (said once: whoever writes it again asks again)
    EXPECT_FALSE(files.failed(path));
    Answer a;
    files.read(path, &a, 1, &Answer::take);
    files.finish();
    EXPECT_EQ(a.calls, 1u);
    EXPECT_FALSE(a.found);
}

// ...by whoever is told of it. Until then what the file was to hold is what it holds for who asks, and it is tried again when
// somebody says so (`/save-all`): once wrong, once said.
TEST(Files, AWriteThatWentWrongIsTriedAgain) {
    TempDir dir;
    base::Workers workers(1);
    Files files(workers, false);
    const std::string path = dir.path + "/a.bin", other = dir.path + "/b.bin";
    std::filesystem::create_directory(temporary_name(path));  // (what it is written into: a directory has the name)
    files.write(path, Bytes{1, 2, 3});
    files.write(other, Bytes{4});
    const u64 mark = files.written();
    EXPECT_FALSE(files.settled(mark));
    files.finish();
    EXPECT_TRUE(files.settled(mark));
    EXPECT_EQ(files.failures(), 1u);
    EXPECT_FALSE(std::filesystem::exists(path));
    Answer a;
    files.read(path, &a, 1, &Answer::take);
    EXPECT_EQ(a.calls, 1u);
    EXPECT_TRUE(a.found);
    EXPECT_EQ(a.bytes, (Bytes{1, 2, 3}));
    std::filesystem::remove(temporary_name(path));
    files.retry();
    EXPECT_FALSE(files.settled(files.written()));
    files.finish();
    EXPECT_EQ(std::filesystem::file_size(path), 3u);
    EXPECT_EQ(files.failures(), 1u);
    files.retry();  // (nothing is left of it)
    EXPECT_EQ(files.busy(), 0u);
}

// Who waits for what was written up to now waits for no more: not for what is written behind it, and not for less - what a later
// write took the place of before it went out is waited for with that.
TEST(Files, WhatWasWrittenByThenIsWaitedFor) {
    TempDir dir;
    base::Workers workers(1);  // (nothing comes back but by finish)
    Files files(workers, false);
    const std::string path = dir.path + "/a.bin", other = dir.path + "/b.bin";
    files.write(path, Bytes{1});
    files.write(path, Bytes{2});
    const u64 mark = files.written();
    files.write(path, Bytes{3});
    files.finish();
    EXPECT_TRUE(files.settled(mark));
    files.write(other, Bytes{4});
    EXPECT_TRUE(files.settled(mark));
    EXPECT_FALSE(files.settled(files.written()));
    files.finish();
    EXPECT_TRUE(files.settled(files.written()));
}
