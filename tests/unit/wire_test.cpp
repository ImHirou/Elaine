// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <cstring>

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "proto/body_limits.hpp"
#include "proto/packets.hpp"
#include "proto/wire.hpp"
#include "server/client_says.hpp"

using namespace proto;

TEST(Reader, PrimitivesRoundTrip) {
    u8 buf[128];
    u8* p = buf;
    p = put_u8(p, 0xAB);
    p = put_be16(p, 0x1234);
    p = put_be32(p, 0xDEADBEEF);
    p = put_be64(p, 0x0102030405060708ull);
    p = put_f32(p, 1.5f);
    p = put_f64(p, -2.25);
    p = put_varint(p, 300);
    p = put_str(p, "hello");
    p = put_uuid(p, Uuid{1, 2});
    Reader r(buf, static_cast<usize>(p - buf));
    EXPECT_EQ(r.u8v(), 0xAB);
    EXPECT_EQ(r.be16(), 0x1234);
    EXPECT_EQ(r.be32(), 0xDEADBEEFu);
    EXPECT_EQ(r.be64(), 0x0102030405060708ull);
    EXPECT_EQ(r.f32(), 1.5f);
    EXPECT_EQ(r.f64(), -2.25);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.str(16), "hello");
    EXPECT_EQ(r.uuid(), (Uuid{1, 2}));
    EXPECT_TRUE(r.done());
}

TEST(Reader, UnderflowIsSticky) {
    const u8 buf[3] = {1, 2, 3};
    Reader r(buf, 3);
    EXPECT_EQ(r.be32(), 0u);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.u8v(), 0);  // nothing is readable after an error
    EXPECT_FALSE(r.done());
}

TEST(Reader, StringLengthLimit) {
    u8 buf[64];
    u8* p = put_str(buf, "0123456789");
    Reader ok(buf, static_cast<usize>(p - buf));
    EXPECT_EQ(ok.str(10), "0123456789");
    Reader bad(buf, static_cast<usize>(p - buf));
    EXPECT_TRUE(bad.str(9).empty());
    EXPECT_FALSE(bad.ok);
}

// Utf8String.read(input, maxLength): three bytes at the most for each of maxLength characters, and then no more characters than
// that - String.length(), to which one beyond the Basic Multilingual Plane is two.
TEST(Reader, AStringOfAClientHoldsSoManyCharacters) {
    const auto read = [](std::string_view s, u32 most) {
        std::vector<u8> buf(s.size() + 64);
        const u8* end = put_str(buf.data(), s);
        Reader r(buf.data(), static_cast<usize>(end - buf.data()));
        const std::string_view got = r.utf(most);
        EXPECT_EQ(got, r.ok ? s : std::string_view());
        return r.done();
    };
    // ...and what it is read as, where that is not what came.
    const auto as = [](std::string_view s, u32 most = 100) {
        std::vector<u8> buf(s.size() + 64);
        const u8* end = put_str(buf.data(), s);
        Reader r(buf.data(), static_cast<usize>(end - buf.data()));
        const std::string got(r.utf(most));
        return r.done() ? got : "(refused)";
    };
    const auto times = [](std::string_view one, u32 n) {
        std::string s;
        while (n--) s += one;
        return s;
    };
    const std::string_view euro = "\xE2\x82\xAC", cow = "\xF0\x9F\x90\x84";
    EXPECT_TRUE(read("", 0));
    EXPECT_FALSE(read("a", 0));
    EXPECT_TRUE(read(times("a", 384), 384));
    EXPECT_FALSE(read(times("a", 385), 384));
    EXPECT_FALSE(read(times("a", 1152), 384));  // (the bytes a line may have, but not the characters)
    EXPECT_TRUE(read(times(euro, 384), 384));
    EXPECT_FALSE(read(times(euro, 385), 384));
    EXPECT_FALSE(read(times(euro, 200) + times("a", 185), 384));
    EXPECT_TRUE(read(times(cow, 192), 384));
    EXPECT_FALSE(read(times(cow, 192) + "a", 384));
    // What is not UTF-8 has a U+FFFD for every fault, as Java 25's String has it (each of these was given to one): a byte
    // that begins nothing, one that is missing, a character in more bytes than it takes, half of a surrogate pair, a code
    // point there is not - alone, and behind what is read eight bytes at a time.
    const std::string_view fault = "\xEF\xBF\xBD";
    const std::pair<std::string_view, u32> kFaults[] = {{"\x80", 1},
                                                        {"\xC3", 1},
                                                        {"\xC0\x80", 2},
                                                        {"\xE0\x9F\xBF", 3},
                                                        {"\xE2\x82", 1},
                                                        {"\xED\xA0\x80", 1},
                                                        {"\xED\xA0\xBD\xED\xB0\x84", 2},
                                                        {"\xF0\x8F\xBF\xBF", 4},
                                                        {"\xF0\x9F\x90", 1},
                                                        {"\xF4\x90\x80\x80", 4},
                                                        {"\xF8\x88\x80\x80\x80", 5},
                                                        {"\xFF", 1}};
    for (const auto& [bad, faults] : kFaults) {
        EXPECT_EQ(as(bad), times(fault, faults));
        EXPECT_EQ(as("abcdefghi" + std::string(bad)), "abcdefghi" + times(fault, faults));
        EXPECT_EQ(as(std::string(bad) + "abcdefghi"), times(fault, faults) + "abcdefghi");
    }
    EXPECT_TRUE(read("\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBD\xF4\x8F\xBF\xBF", 5));  // (what stands beside those)
    // A client's own way there (netty's writeUtf8): the first half of a cow whose second a text field cut off, in front of an e
    // with an accent - '?', and that character as one byte. It is the characters they are read as that count.
    EXPECT_EQ(as("\?\xE9tait"), "?\xEF\xBF\xBDtait");
    EXPECT_EQ(as("\?\xE9\xC3\xA9"), "?\xEF\xBF\xBD\xC3\xA9");
    EXPECT_EQ(as("\x80\x80\x80", 3), times(fault, 3));
    EXPECT_EQ(as("\x80\x80\x80\x80", 3), "(refused)");
    // The strings of one packet are good side by side.
    const std::string_view two[] = {mend_utf8("a\xFF"), mend_utf8("b\xFF")};
    EXPECT_EQ(two[0], "a\xEF\xBF\xBD");
    EXPECT_EQ(two[1], "b\xEF\xBF\xBD");
}

TEST(Wire, BlockPosPacking) {
    // Values from the protocol documentation's worked example.
    EXPECT_EQ(pack_block_pos(18357644, 831, -20882616), 0x4607632C15B4833Full);
    EXPECT_EQ(pack_block_pos(0, 0, 0), 0u);
}

TEST(Wire, BitSetIsLittleEndianBytes) {
    // What BitSet.toByteArray() returns for these sets, behind a VarInt byte count.
    const auto enc = [](u64 bits) {
        u8 buf[kBitSetMaxBytes + 8];
        std::memset(buf, 0xEE, sizeof buf);
        u8* end = put_bit_set(buf, bits);
        EXPECT_LE(end - buf, static_cast<std::ptrdiff_t>(kBitSetMaxBytes));
        for (usize i = kBitSetMaxBytes; i < sizeof buf; ++i) EXPECT_EQ(buf[i], 0xEE) << "wrote past the bound";
        return std::vector<u8>(buf, end);
    };
    EXPECT_EQ(enc(0), (std::vector<u8>{0x00}));
    EXPECT_EQ(enc(0b110), (std::vector<u8>{0x01, 0x06}));
    EXPECT_EQ(enc(1u << 11), (std::vector<u8>{0x02, 0x00, 0x08}));
    EXPECT_EQ(enc(0x3FFFFFF), (std::vector<u8>{0x04, 0xFF, 0xFF, 0xFF, 0x03}));  // all 26 light sections
    EXPECT_EQ(enc(1ull << 63), (std::vector<u8>{0x08, 0, 0, 0, 0, 0, 0, 0, 0x80}));
}

TEST(Wire, NbtTextIsNamelessStringTag) {
    u8 buf[64];
    const u8* end = put_nbt_text(buf, "hi");
    ASSERT_EQ(end - buf, 5);
    const u8 expect[] = {8, 0, 2, 'h', 'i'};
    EXPECT_EQ(0, std::memcmp(buf, expect, 5));
}

TEST(Wire, ModifiedUtf8) {
    u8 buf[64];
    // U+1F600 as UTF-8 (F0 9F 98 80) becomes the surrogate pair D83D DE00, 3 bytes each.
    const u8* end = put_mutf8(buf, "\xF0\x9F\x98\x80");
    const u8 expect[] = {0xED, 0xA0, 0xBD, 0xED, 0xB8, 0x80};
    ASSERT_EQ(end - buf, 6);
    EXPECT_EQ(0, std::memcmp(buf, expect, 6));
    end = put_mutf8(buf, std::string_view("a\0b", 3));
    const u8 expect2[] = {'a', 0xC0, 0x80, 'b'};
    ASSERT_EQ(end - buf, 4);
    EXPECT_EQ(0, std::memcmp(buf, expect2, 4));
    end = put_mutf8(buf, "\xD0\x9F\xE2\x82\xAC");  // 2- and 3-byte sequences pass through
    ASSERT_EQ(end - buf, 5);
}

TEST(Wire, JsonEscape) {
    std::string out;
    json_escape(out, "a\"b\\c\n\x01");
    EXPECT_EQ(out, "a\\\"b\\\\c\\n\\u0001");
}

// ClientboundPlayerInfoUpdatePacket with UPDATE_GAME_MODE alone: the actions as one byte, the
// number of entries, and per entry its UUID and the mode as a VarInt.
TEST(Packets, PlayerInfoGameModeLayout) {
    const cb::PlayerInfoGameMode pkt{Uuid{0x0102030405060708ull, 0x090A0B0C0D0E0F10ull}, 3};
    u8 buf[64];
    const u8* end = pkt.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), pkt.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.u8v(), 0b100);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.be64(), 0x0102030405060708ull);
    EXPECT_EQ(r.be64(), 0x090A0B0C0D0E0F10ull);
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_TRUE(r.done());
}

// ...and with UPDATE_LATENCY alone: an entry is a UUID and the milliseconds as a VarInt.
TEST(Packets, PlayerInfoLatencyLayout) {
    const cb::PlayerLatency entries[] = {{Uuid{1, 2}, 0}, {Uuid{0x0102030405060708ull, 0x090A0B0C0D0E0F10ull}, 300}};
    const cb::PlayerInfoLatency pkt{entries};
    u8 buf[64];
    const u8* end = pkt.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), pkt.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.u8v(), 0b10000);
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_EQ(r.uuid(), (Uuid{1, 2}));
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.be64(), 0x0102030405060708ull);
    EXPECT_EQ(r.be64(), 0x090A0B0C0D0E0F10ull);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_TRUE(r.done());
}

// ClientboundProjectilePowerPacket: "output.writeVarInt(id); output.writeDouble(accelerationPower)" - a small
// fireball's 0.1 (AbstractHurtingProjectile.INITAL_ACCELERATION_POWER), and half of it after a deflection.
TEST(Packets, ProjectilePowerLayout) {
    for (const double power : {0.1, 0.05}) {
        const cb::ProjectilePower pkt{300, power};
        u8 buf[32];
        const u8* end = pkt.encode(buf);
        ASSERT_LE(static_cast<usize>(end - buf), pkt.bound());
        Reader r(buf, static_cast<usize>(end - buf));
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.f64(), power);
        EXPECT_TRUE(r.done());
    }
}

// ServerboundRenameItemPacket: readUtf - a VarInt of bytes and the name, 32767 characters at the most.
TEST(Packets, RenameItemLayout) {
    const u8 bytes[] = {0x06, 'P', 'i', 'c', 'k', 0xC3, 0xA9};
    Reader r(bytes, sizeof bytes);
    EXPECT_EQ(sb::RenameItem::decode(r).name, "Pick\xC3\xA9");
    EXPECT_TRUE(r.done());
    const u8 empty[] = {0x00};
    Reader r0(empty, sizeof empty);
    EXPECT_EQ(sb::RenameItem::decode(r0).name, "");
    EXPECT_TRUE(r0.done());
    const u8 cut[] = {0x09, 'P', 'i'};  // more bytes than there are
    Reader r1(cut, sizeof cut);
    sb::RenameItem::decode(r1);
    EXPECT_FALSE(r1.ok);
}

// ServerboundSelectBundleItemPacket: "readVarInt(), readVarInt()" - the slot, and which of the bundle's stacks; -1 is five bytes.
TEST(Packets, BundleItemSelectedLayout) {
    const u8 bytes[] = {0x24, 0x02, 0x80, 0x80, 0x80, 0x80, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    Reader r(bytes, sizeof bytes);
    const auto picked = sb::BundleItemSelected::decode(r);
    EXPECT_EQ(picked.slot, 36);
    EXPECT_EQ(picked.index, 2);
    const auto none = sb::BundleItemSelected::decode(r);
    EXPECT_EQ(none.slot, INT32_MIN);
    EXPECT_EQ(none.index, -1);
    EXPECT_TRUE(r.done());
    sb::BundleItemSelected::decode(r);
    EXPECT_FALSE(r.ok);
    // "if (this.selectedItemIndex < 0 && this.selectedItemIndex != -1) throw new IllegalArgumentException(...)"
    for (const i32 wrong : {-2, INT32_MIN}) {
        u8 b[16] = {0x24};
        Reader bad(b, static_cast<usize>(put_varint(b + 1, static_cast<u32>(wrong)) - b));
        sb::BundleItemSelected::decode(bad);
        EXPECT_FALSE(bad.ok) << wrong;
    }
}

// ServerboundEditBookPacket: a VarInt, at most a hundred strings of at most 1024 characters, an optional string of at most 32.
TEST(Packets, EditBookLayout) {
    const u8 bytes[] = {0x28, 0x02, 0x02, 'h', 'i', 0x00, 0x01, 0x03, 'O', 0xC3, 0xA9};
    Reader r(bytes, sizeof bytes);
    const auto book = sb::EditBook::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(book.slot, 40);
    ASSERT_EQ(book.pages, 2u);
    EXPECT_EQ(book.page[0], "hi");
    EXPECT_EQ(book.page[1], "");
    EXPECT_TRUE(book.has_title);
    EXPECT_EQ(book.title, "O\xC3\xA9");
    const u8 plain[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x00, 0x00};
    Reader r0(plain, sizeof plain);
    const auto none = sb::EditBook::decode(r0);
    EXPECT_TRUE(r0.done());
    EXPECT_EQ(none.slot, -1);
    EXPECT_EQ(none.pages, 0u);
    EXPECT_FALSE(none.has_title);
    // A page and a title too long by one character, a page too many, fewer pages than none: they do not decode.
    const auto reads = [](u32 pages, u32 page_chars, u32 title_chars) {
        std::vector<u8> b = {0x00};
        const auto text = [&](u32 chars) {
            u8 n[8];
            b.insert(b.end(), n, put_varint(n, chars));
            b.insert(b.end(), chars, 'a');
        };
        u8 n[8];
        b.insert(b.end(), n, put_varint(n, pages));
        for (u32 i = 0; i < std::min(pages, 101u); ++i) text(page_chars);
        b.push_back(1);
        text(title_chars);
        Reader in(b.data(), b.size());
        sb::EditBook::decode(in);
        return in.done();
    };
    EXPECT_TRUE(reads(100, 1024, 32));
    EXPECT_FALSE(reads(1, 1025, 32));
    EXPECT_FALSE(reads(1, 1024, 33));
    EXPECT_FALSE(reads(101, 1, 1));
    EXPECT_FALSE(reads(~0u, 1, 1));
}

// ClientboundOpenBookPacket: InteractionHand.STREAM_CODEC, an id.
TEST(Packets, OpenBookLayout) {
    u8 buf[32];
    const cb::OpenBook book{1};
    const usize n = static_cast<usize>(book.encode(buf) - buf);
    EXPECT_LE(n, book.bound());
    Reader r(buf, n);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_TRUE(r.done());
}

// A block position as BlockPos.STREAM_CODEC writes it (x:26 | z:26 | y:12), big-endian, into `p`.
static u8* pos_bytes(u8* p, i32 x, i32 y, i32 z) {
    const u64 v = (static_cast<u64>(x & 0x3FFFFFF) << 38) | (static_cast<u64>(z & 0x3FFFFFF) << 12) | static_cast<u64>(y & 0xFFF);
    for (i32 i = 7; i >= 0; --i) *p++ = static_cast<u8>(v >> (i * 8));
    return p;
}
static u8* str_bytes(u8* p, std::string_view s) {
    *p++ = static_cast<u8>(s.size());
    std::memcpy(p, s.data(), s.size());
    return p + s.size();
}

// ServerboundSetJigsawBlockPacket: the block, three identifiers, the final state, the joint by its name - anything
// but "rollable" is aligned - then the selection priority and the placement priority (VarInts). A name that is no
// identifier does not decode.
TEST(Packets, SetJigsawBlockLayout) {
    u8 buf[128];
    u8* p = pos_bytes(buf, 1, -60, 2);
    p = str_bytes(str_bytes(str_bytes(p, "start"), "minecraft:end"), "village/houses");
    p = str_bytes(str_bytes(p, "minecraft:stone"), "rollable");
    *p++ = 0x03;
    *p++ = 0x07;
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::SetJigsawBlock j = sb::SetJigsawBlock::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(j.pos.x, 1);
    EXPECT_EQ(j.pos.y, -60);
    EXPECT_EQ(j.pos.z, 2);
    EXPECT_EQ(j.name, "start");
    EXPECT_EQ(j.target, "minecraft:end");
    EXPECT_EQ(j.pool, "village/houses");
    EXPECT_EQ(j.final_state, "minecraft:stone");
    EXPECT_EQ(j.joint, 0u);
    EXPECT_EQ(j.selection_priority, 3);
    EXPECT_EQ(j.placement_priority, 7);
    p = pos_bytes(buf, 0, 0, 0);
    p = str_bytes(str_bytes(str_bytes(str_bytes(str_bytes(p, "Not An Id"), "a"), "b"), "c"), "whatever");
    *p++ = 0;
    *p++ = 0;
    Reader bad(buf, static_cast<usize>(p - buf));
    EXPECT_EQ(sb::SetJigsawBlock::decode(bad).joint, 1u);
    EXPECT_FALSE(bad.ok);
}

// ServerboundSetStructureBlockPacket: the block, what to do and the mode (readEnum), the name, the offset and the size
// (a byte each, held to -48..48 and 0..48), the mirror (readEnum), the rotation (an id that wraps), the metadata, the
// integrity (a float, held to 0..1), the seed (a VarLong), a byte of flags.
TEST(Packets, SetStructureBlockLayout) {
    u8 buf[128];
    u8* p = pos_bytes(buf, -3, 70, 9);
    *p++ = 3;
    *p++ = 0;
    p = str_bytes(p, "house");
    for (const u8 b : {0xC0, 0x01, 0x7F, 0x05, 0xFF, 0x40}) *p++ = b;  // -64, 1, 127; 5, -1, 64
    *p++ = 2;
    *p++ = 5;  // (a rotation of five: one)
    p = str_bytes(p, "meta");
    for (const u8 b : {0x40, 0x00, 0x00, 0x00}) *p++ = b;  // 2.0f
    for (const u8 b : {0xAC, 0x02}) *p++ = b;              // 300
    *p++ = 1 | 8;
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::SetStructureBlock s = sb::SetStructureBlock::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(s.update_type, 3u);
    EXPECT_EQ(s.mode, 0u);
    EXPECT_EQ(s.name, "house");
    EXPECT_EQ(s.offset[0], -48);
    EXPECT_EQ(s.offset[1], 1);
    EXPECT_EQ(s.offset[2], 48);
    EXPECT_EQ(s.size[0], 5);
    EXPECT_EQ(s.size[1], 0);
    EXPECT_EQ(s.size[2], 48);
    EXPECT_EQ(s.mirror, 2u);
    EXPECT_EQ(s.rotation, 1u);
    EXPECT_EQ(s.data, "meta");
    EXPECT_EQ(s.integrity, 1.0f);
    EXPECT_EQ(s.seed, 300);
    EXPECT_TRUE(s.ignore_entities && s.strict && !s.show_air && !s.show_bounding_box);
}

// ServerboundSetCommandBlockPacket: the block, the command, the mode (an index of SEQUENCE, AUTO, REDSTONE - one
// beyond them is no packet), a byte of flags: 1 track output, 2 conditional, 4 automatic.
TEST(Packets, SetCommandBlockLayout) {
    u8 buf[64];
    u8* p = pos_bytes(buf, -3, 70, 12);
    p = str_bytes(p, "say hi");
    *p++ = 1;      // AUTO
    *p++ = 1 | 4;  // tracks its output, automatic, not conditional
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::SetCommandBlock c = sb::SetCommandBlock::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(c.pos.x, -3);
    EXPECT_EQ(c.pos.y, 70);
    EXPECT_EQ(c.pos.z, 12);
    EXPECT_EQ(c.command, "say hi");
    EXPECT_EQ(c.mode, 1u);
    EXPECT_TRUE(c.track_output && c.automatic && !c.conditional);
    buf[8 + 7] = 3;  // a fourth mode
    Reader bad(buf, static_cast<usize>(p - buf));
    (void)sb::SetCommandBlock::decode(bad);
    EXPECT_FALSE(bad.ok);
}

// ServerboundSetCommandMinecartPacket: the minecart's entity id (VarInt), the command, whether it tracks its output.
TEST(Packets, SetCommandMinecartLayout) {
    u8 buf[32];
    u8* p = buf;
    *p++ = 0x96, *p++ = 0x01;  // 150
    p = str_bytes(p, "list");
    *p++ = 1;
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::SetCommandMinecart c = sb::SetCommandMinecart::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(c.entity, 150u);
    EXPECT_EQ(c.command, "list");
    EXPECT_TRUE(c.track_output);
}

// ServerboundSetTestBlockPacket: the block, the mode (an id; the first for one that is none), the message.
TEST(Packets, SetTestBlockLayout) {
    u8 buf[64];
    u8* p = pos_bytes(buf, 0, 1, 2);
    *p++ = 9;
    p = str_bytes(p, "hi");
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::SetTestBlock t = sb::SetTestBlock::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(t.mode, 0u);
    EXPECT_EQ(t.message, "hi");
}

// ServerboundTestInstanceBlockActionPacket: the block, the action (an id), then TestInstanceBlockEntity.Data: the
// test (optional identifier), the size (three VarInts), the rotation, ignore entities, the status, the error
// message (optional component).
TEST(Packets, TestInstanceBlockActionLayout) {
    u8 buf[64];
    u8* p = pos_bytes(buf, 5, 6, 7);
    *p++ = 1;
    *p++ = 1;
    p = str_bytes(p, "minecraft:always_pass");
    for (const u8 b : {1, 2, 3, 6, 1, 2, 0}) *p++ = b;  // size 1 2 3, rotation 6 (two), ignore, status 2, no error
    Reader r(buf, static_cast<usize>(p - buf));
    const sb::TestInstanceBlockAction t = sb::TestInstanceBlockAction::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(t.action, 1u);
    EXPECT_TRUE(t.has_test);
    EXPECT_EQ(t.test, "minecraft:always_pass");
    EXPECT_EQ(t.size[0], 1);
    EXPECT_EQ(t.size[2], 3);
    EXPECT_EQ(t.rotation, 2u);
    EXPECT_TRUE(t.ignore_entities);
    EXPECT_EQ(t.status, 2u);
    EXPECT_TRUE(t.error.empty());
    const u8 with_error[] = {0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 8, 0, 1, 'x'};  // a string tag "x"
    Reader e(with_error, sizeof with_error);
    const sb::TestInstanceBlockAction te = sb::TestInstanceBlockAction::decode(e);
    EXPECT_TRUE(e.done());
    EXPECT_EQ(te.error.size(), 4u);
}

// ServerboundSetBeaconPacket: two optional effects, each a bool and a holder (the registry's id).
TEST(Packets, SetBeaconLayout) {
    const u8 bytes[] = {1, 3, 0};
    Reader r(bytes, sizeof bytes);
    const sb::SetBeacon b = sb::SetBeacon::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_TRUE(b.has_primary);
    EXPECT_EQ(b.primary, 3u);
    EXPECT_FALSE(b.has_secondary);
}

// ClientboundTestInstanceBlockStatus: the status (a component's tag), then an optional Vec3i (three VarInts).
TEST(Packets, TestInstanceBlockStatusLayout) {
    const u8 status[] = {8, 0, 2, 'o', 'k'};
    cb::TestInstanceBlockStatus pkt{status};
    pkt.has_size = true;
    pkt.size[0] = 1, pkt.size[1] = 300, pkt.size[2] = 3;
    u8 buf[64];
    const u8* end = pkt.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), pkt.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.u8v(), 8);
    r.bytes(4);
    EXPECT_TRUE(r.boolean());
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_TRUE(r.done());
}

// ClientboundGameTestHighlightPosPacket: two block positions, a long each - x and z of 26 bits, y of 12.
TEST(Packets, GameTestHighlightPosLayout) {
    const cb::GameTestHighlightPos pkt{{-1, 2, 3}, {4, -5, 6}};
    u8 buf[32];
    const u8* end = pkt.encode(buf);
    ASSERT_EQ(static_cast<usize>(end - buf), pkt.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.be64(), 0x3FFFFFFull << 38 | 3ull << 12 | 2);
    EXPECT_EQ(r.be64(), 4ull << 38 | 6ull << 12 | 0xFFB);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(cb::GameTestHighlightPos::kId, 0x2Au);
}

// ServerboundChangeGameModePacket: GameType.STREAM_CODEC, a VarInt.
TEST(Packets, ChangeGameModeLayout) {
    const u8 bytes[] = {0x02};
    Reader r(bytes, sizeof bytes);
    EXPECT_EQ(sb::ChangeGameMode::decode(r).mode, 2u);
    EXPECT_TRUE(r.done() && r.ok);
}

// ClientboundPlayerRotationPacket: FLOAT yRot, BOOL relativeY, FLOAT xRot, BOOL relativeX (StreamCodec.composite).
TEST(Packets, PlayerRotationLayout) {
    const cb::PlayerRotation rot{-37.25f, true, 90.0f, false};
    u8 buf[16];
    const u8* end = rot.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), rot.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.f32(), -37.25f);
    EXPECT_TRUE(r.boolean());
    EXPECT_EQ(r.f32(), 90.0f);
    EXPECT_FALSE(r.boolean());
    EXPECT_TRUE(r.done());
}

// ClientboundTransferPacket.STREAM_CODEC: STRING_UTF8 host, VAR_INT port, a map of two strings (how many, then each) - of which
// `/transfer` has none.
TEST(Packets, TransferLayout) {
    const cb::Transfer to{"play.example.net", 25565};
    u8 buf[64];
    const u8* end = to.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), to.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.str(32767 * 3), "play.example.net");
    EXPECT_EQ(r.varint(), 25565u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());
}

// ClientboundAddEntityMotionPacket.STREAM_CODEC: VAR_INT id, Vec3.LP_STREAM_CODEC impulse. (The bytes of the vector are those
// that a vanilla server sent of the same one as a velocity: EntityLayoutsAreWhatVanillaSent.)
TEST(Packets, AddEntityMotionLayout) {
    const auto bytes = [](const cb::AddEntityMotion& m) {
        u8 buf[32];
        const u8* end = m.encode(buf);
        EXPECT_LE(static_cast<usize>(end - buf), m.bound());
        return std::vector<u8>(static_cast<const u8*>(buf), end);
    };
    EXPECT_EQ(bytes({300, 0.0, static_cast<double>(0.42f), 0.0}),
              (std::vector<u8>{0xAC, 0x02, 0xF9, 0xFF, 0x7F, 0xFF, 0x6B, 0x81}));
    EXPECT_EQ(bytes({5, 0.0, 0.0, 0.0}), (std::vector<u8>{5, 0}));  // thrown by nothing: it is told so all the same
    EXPECT_NE(ids::play::cb::kAddEntityMotion, ids::play::cb::kSetEntityMotion);
}

// ClientboundSetCameraPacket: the entity's id, a VarInt. ServerboundSpectatorActionPacket: an
// OptionalInt as the id + 1, 0 for none. ServerboundTeleportToEntityPacket: a UUID.
TEST(Packets, SpectatorLayouts) {
    const cb::SetCamera cam{300};
    u8 buf[16];
    const u8* end = cam.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), cam.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_TRUE(r.done());

    const u8 none[] = {0x00}, some[] = {0xAD, 0x02};  // 301: entity 300
    Reader r0(none, sizeof none), r1(some, sizeof some);
    EXPECT_FALSE(sb::SpectatorAction::decode(r0).has_entity);
    const auto act = sb::SpectatorAction::decode(r1);
    EXPECT_TRUE(act.has_entity);
    EXPECT_EQ(act.entity_id, 300);
    EXPECT_TRUE(r0.done() && r1.done());

    const u8 id[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    Reader r2(id, sizeof id);
    const auto to = sb::TeleportToEntity::decode(r2);
    EXPECT_EQ(to.uuid.hi, 0x0102030405060708ull);
    EXPECT_EQ(to.uuid.lo, 0x090A0B0C0D0E0F10ull);
    EXPECT_TRUE(r2.done());
}

// What a hit, a death and a return are told with (26.3: ClientboundSetHealthPacket,
// ClientboundDamageEventPacket, ClientboundHurtAnimationPacket, ClientboundPlayerCombatKillPacket /
// Enter / End, ClientboundRespawnPacket with its CommonPlayerSpawnInfo, ServerboundClientCommandPacket).
// Mob effects (26.3: ClientboundUpdateMobEffectPacket - "writeVarInt(entityId); MobEffect.STREAM_CODEC;
// writeVarInt(amplifier); writeVarInt(durationTicks); writeByte(flags)" - ClientboundRemoveMobEffectPacket, and
// the PARTICLES entity data: ParticleTypes.STREAM_CODEC over a list, a ColorParticleOption's colour an int).
TEST(Packets, MobEffectLayoutsAreTheJars) {
    u8 buf[256];
    const auto encoded = [&](const auto& pkt) {
        const u8* end = pkt.encode(buf);
        EXPECT_LE(static_cast<usize>(end - buf), pkt.bound());
        return Reader(buf, static_cast<usize>(end - buf));
    };
    {  // an effect that lasts for ever is -1 ticks: five bytes of VarInt
        Reader r = encoded(cb::UpdateMobEffect{300, 39, 255, -1, cb::UpdateMobEffect::kVisible | cb::UpdateMobEffect::kBlend});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.varint(), 39u);
        EXPECT_EQ(r.varint(), 255u);
        EXPECT_EQ(static_cast<i32>(r.varint()), -1);
        EXPECT_EQ(r.u8v(), 2 | 8);
        EXPECT_TRUE(r.done());
    }
    {
        Reader r = encoded(cb::UpdateMobEffect{1, 0, 0, 600, 7});
        EXPECT_EQ(r.varint(), 1u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(r.varint(), 600u);
        EXPECT_EQ(r.u8v(), 7);
        EXPECT_TRUE(r.done());
    }
    {
        Reader r = encoded(cb::RemoveMobEffect{300, 18});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.varint(), 18u);
        EXPECT_TRUE(r.done());
    }
    {  // two particles: the coloured one with its colour, another with nothing
        struct P {
            u32 type, argb;
        };
        const P shown[] = {{28, 0xFF33EBFFu}, {124, 0}};
        const u8* end = cb::put_entity_particles(buf, 10, std::span<const P>(shown), 28);
        Reader r(buf, static_cast<usize>(end - buf));
        EXPECT_EQ(r.u8v(), 10);
        EXPECT_EQ(r.varint(), 17u);  // EntityDataSerializers.PARTICLES
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.varint(), 28u);
        EXPECT_EQ(r.be32(), 0xFF33EBFFu);
        EXPECT_EQ(r.varint(), 124u);
        EXPECT_TRUE(r.done());
        EXPECT_LE(static_cast<usize>(end - buf), 7u + 9u * 2u);
    }
}

TEST(Packets, MapItemDataLayoutIsTheJars) {
    // ClientboundMapItemDataPacket: MapId (VarInt), byte scale, boolean locked, Optional<List<MapDecoration>>
    // - each the kind's id (VarInt), three bytes, an Optional<Component> - and Optional<MapPatch>: a width
    // of 0 for none, else the height, the corner and a byte array.
    u8 buf[512];
    const auto encoded = [&](const cb::MapItemData& pkt) {
        const u8* end = pkt.encode(buf);
        EXPECT_LE(static_cast<usize>(end - buf), pkt.bound());
        return Reader(buf, static_cast<usize>(end - buf));
    };
    const cb::MapItemData::Decoration marks[2] = {{0, -79, 12, 15}, {26, -128, 127, 8}};
    const u8 colors[6] = {60, 61, 62, 104, 105, 106};
    {  // both
        Reader r = encoded({300, 2, false, true, marks, 3, 2, 125, 126, colors});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.u8v(), 2u);
        EXPECT_FALSE(r.boolean());
        EXPECT_TRUE(r.boolean());
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(static_cast<i8>(r.u8v()), -79);
        EXPECT_EQ(r.u8v(), 12u);
        EXPECT_EQ(r.u8v(), 15u);
        EXPECT_FALSE(r.boolean());  // no name
        EXPECT_EQ(r.varint(), 26u);
        EXPECT_EQ(static_cast<i8>(r.u8v()), -128);
        EXPECT_EQ(r.u8v(), 127u);
        EXPECT_EQ(r.u8v(), 8u);
        EXPECT_FALSE(r.boolean());
        EXPECT_EQ(r.u8v(), 3u);    // width
        EXPECT_EQ(r.u8v(), 2u);    // height
        EXPECT_EQ(r.u8v(), 125u);  // startX
        EXPECT_EQ(r.u8v(), 126u);  // startY
        EXPECT_EQ(r.varint(), 6u);
        for (const u8 c : colors) EXPECT_EQ(r.u8v(), c);
        EXPECT_TRUE(r.done());
    }
    {  // a mark with a name (Optional<Component>: a tag without one of its own)
        const u8 name[] = {8, 0, 2, 'H', 'i'};
        const cb::MapItemData::Decoration named[2] = {{10, 1, 2, 8, name}, {11, 3, 4, 8, {}}};
        Reader r = encoded({7, 0, false, true, named, 0, 0, 0, 0, {}});
        r.bytes(3);
        EXPECT_TRUE(r.boolean());
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.varint(), 10u);
        r.bytes(3);
        EXPECT_TRUE(r.boolean());
        for (const u8 b : name) EXPECT_EQ(r.u8v(), b);
        EXPECT_EQ(r.varint(), 11u);
        r.bytes(3);
        EXPECT_FALSE(r.boolean());
        EXPECT_EQ(r.u8v(), 0u);
        EXPECT_TRUE(r.done());
    }
    {  // neither: "no marks" is a false, "no colours" a width of 0
        Reader r = encoded({7, 0, true, false, {}, 0, 0, 0, 0, {}});
        EXPECT_EQ(r.varint(), 7u);
        EXPECT_EQ(r.u8v(), 0u);
        EXPECT_TRUE(r.boolean());
        EXPECT_FALSE(r.boolean());
        EXPECT_EQ(r.u8v(), 0u);
        EXPECT_TRUE(r.done());
    }
    {  // marks that are none at all are still marks: a count of 0
        Reader r = encoded({7, 4, false, true, {}, 0, 0, 0, 0, {}});
        EXPECT_EQ(r.varint(), 7u);
        EXPECT_EQ(r.u8v(), 4u);
        EXPECT_FALSE(r.boolean());
        EXPECT_TRUE(r.boolean());
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_EQ(r.u8v(), 0u);
        EXPECT_TRUE(r.done());
    }
}

TEST(Packets, HealthAndDeathLayoutsAreTheJars) {
    u8 buf[256];
    const auto encoded = [&](const auto& pkt) {
        const u8* end = pkt.encode(buf);
        EXPECT_LE(static_cast<usize>(end - buf), pkt.bound());
        return Reader(buf, static_cast<usize>(end - buf));
    };
    {  // float health, VarInt food, float saturation
        Reader r = encoded(cb::SetHealth{13.5f, 300, 5.0f});
        EXPECT_EQ(r.f32(), 13.5f);
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.f32(), 5.0f);
        EXPECT_TRUE(r.done());
    }
    {  // ClientboundSetExperiencePacket: "writeFloat(experienceProgress); writeVarInt(experienceLevel);
       // writeVarInt(totalExperience)"
        // - the level before the total, though the class's fields and its constructor have them the other way round.
        cb::SetExperience packet{};
        packet.progress = 0.25f, packet.total = 1395, packet.level = 30;
        Reader r = encoded(packet);
        EXPECT_EQ(r.f32(), 0.25f);
        EXPECT_EQ(r.varint(), 30u);
        EXPECT_EQ(r.varint(), 1395u);
        EXPECT_TRUE(r.done());
    }
    {  // ClientboundChangeDifficultyPacket: Difficulty.STREAM_CODEC (the id, a VarInt), boolean locked
        Reader r = encoded(cb::ChangeDifficulty{3, true});
        EXPECT_EQ(r.varint(), 3u);
        EXPECT_TRUE(r.boolean());
        EXPECT_TRUE(r.done());
    }
    {  // ClientboundCooldownPacket: Identifier cooldownGroup, VarInt duration
        Reader r = encoded(cb::Cooldown{"minecraft:chorus_fruit", 20});
        EXPECT_EQ(r.str(64), "minecraft:chorus_fruit");
        EXPECT_EQ(r.varint(), 20u);
        EXPECT_TRUE(r.done());
    }
    {  // the entity, the type's id in the registry, cause + 1, direct + 1, no place
        Reader r = encoded(cb::DamageEvent{300, 17, 41, -1});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.varint(), 17u);
        EXPECT_EQ(r.varint(), 42u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_FALSE(r.boolean());
        EXPECT_TRUE(r.done());
        cb::DamageEvent from{7, 9};
        from.has_position = true;
        from.x = 1.5, from.y = -2.0, from.z = 1.0E6;
        Reader q = encoded(from);
        EXPECT_EQ(q.varint(), 7u);
        EXPECT_EQ(q.varint(), 9u);
        EXPECT_EQ(q.varint(), 0u);
        EXPECT_EQ(q.varint(), 0u);
        EXPECT_TRUE(q.boolean());
        EXPECT_EQ(q.f64(), 1.5);
        EXPECT_EQ(q.f64(), -2.0);
        EXPECT_EQ(q.f64(), 1.0E6);
        EXPECT_TRUE(q.done());
    }
    {
        Reader r = encoded(cb::HurtAnimation{300, 123.5f});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.f32(), 123.5f);
        EXPECT_TRUE(r.done());
    }
    {  // the player, then a text component as a tag: here a string tag, "gone"
        const u8 message[] = {0x08, 0x00, 0x04, 'g', 'o', 'n', 'e'};
        Reader r = encoded(cb::PlayerCombatKill{300, message});
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.remaining(), sizeof message);
        EXPECT_EQ(std::memcmp(buf + 2, message, sizeof message), 0);
    }
    EXPECT_TRUE(encoded(cb::PlayerCombatEnter{}).done());
    {
        Reader r = encoded(cb::PlayerCombatEnd{250});
        EXPECT_EQ(r.varint(), 250u);
        EXPECT_TRUE(r.done());
    }
    {
        cb::Respawn pkt{};
        pkt.dimension_type = 2;
        pkt.dimension = "minecraft:overworld";
        pkt.game_mode = 2;
        pkt.previous_game_mode = -1;
        pkt.is_flat = true;
        pkt.portal_cooldown = 7;
        pkt.sea_level = 63;
        pkt.data_to_keep = 0;
        Reader r = encoded(pkt);
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.str(64), "minecraft:overworld");
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.varint(), 0u);  // no game mode before: OPTIONAL_VAR_INT
        EXPECT_TRUE(r.boolean());   // flat
        EXPECT_FALSE(r.boolean());  // no death location
        EXPECT_EQ(r.varint(), 7u);
        EXPECT_EQ(r.varint(), 63u);
        EXPECT_EQ(r.u8v(), 0);
        EXPECT_TRUE(r.done());
        // ...and with where it died: a GlobalPos - the dimension, a BlockPos
        pkt.previous_game_mode = 1;
        pkt.has_death = true;
        pkt.death_dimension = "minecraft:the_nether";
        pkt.death_pos = {-5, 70, 12};
        pkt.data_to_keep = 1;
        Reader q = encoded(pkt);
        q.varint();
        q.str(64);
        q.varint();
        EXPECT_EQ(q.varint(), 2u);
        q.boolean();
        EXPECT_TRUE(q.boolean());
        EXPECT_EQ(q.str(64), "minecraft:the_nether");
        const BlockPos at = unpack_block_pos(q.be64());
        EXPECT_EQ(at.x, -5);
        EXPECT_EQ(at.y, 70);
        EXPECT_EQ(at.z, 12);
        q.varint();
        q.varint();
        EXPECT_EQ(q.u8v(), 1);
        EXPECT_TRUE(q.done());
    }
    // The same of a login (ClientboundLoginPacket): what is the server's, CommonPlayerSpawnInfo, and who is trusted.
    for (const bool died : {false, true}) {
        const std::string_view levels[] = {"minecraft:overworld", "x:arena"};
        cb::Login pkt{};
        pkt.entity_id = 70000;
        pkt.hardcore = true;
        pkt.dimensions = levels;
        pkt.max_players = 500, pkt.view_distance = 10, pkt.simulation_distance = 8;
        pkt.show_death_screen = true;
        pkt.dimension_type = 3;
        pkt.dimension = "x:arena";
        pkt.game_mode = 1;
        pkt.previous_game_mode = -1;
        pkt.is_flat = true;
        pkt.has_death = died;
        if (died) pkt.death_dimension = "minecraft:the_end", pkt.death_pos = {-5, 70, 12};
        pkt.portal_cooldown = 7;
        pkt.sea_level = static_cast<u32>(-63);
        pkt.enforces_secure_chat = true;
        Reader r = encoded(pkt);
        EXPECT_EQ(r.be32(), 70000u);
        EXPECT_TRUE(r.boolean());  // hardcore
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.str(64), "minecraft:overworld");
        EXPECT_EQ(r.str(64), "x:arena");
        EXPECT_EQ(r.varint(), 500u);
        EXPECT_EQ(r.varint(), 10u);
        EXPECT_EQ(r.varint(), 8u);
        EXPECT_FALSE(r.boolean());  // reducedDebugInfo
        EXPECT_TRUE(r.boolean());   // showDeathScreen
        EXPECT_FALSE(r.boolean());  // doLimitedCrafting
        EXPECT_EQ(r.varint(), 3u);
        EXPECT_EQ(r.str(64), "x:arena");
        EXPECT_EQ(r.varint(), 1u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_TRUE(r.boolean());  // flat
        EXPECT_EQ(r.boolean(), died);
        if (died) {
            EXPECT_EQ(r.str(64), "minecraft:the_end");
            const BlockPos at = unpack_block_pos(r.be64());
            EXPECT_TRUE(at.x == -5 && at.y == 70 && at.z == 12);
        }
        EXPECT_EQ(r.varint(), 7u);
        EXPECT_EQ(static_cast<i32>(r.varint()), -63);
        EXPECT_FALSE(r.boolean());  // onlineMode
        EXPECT_TRUE(r.boolean());   // enforcesSecureChat
        EXPECT_TRUE(r.done());
    }
    const u8 respawn[] = {0x00}, stats[] = {0x01};  // ServerboundClientCommandPacket.Action, by ordinal
    Reader r0(respawn, sizeof respawn), r1(stats, sizeof stats);
    EXPECT_EQ(sb::ClientCommand::decode(r0).action, sb::ClientCommand::kPerformRespawn);
    EXPECT_EQ(sb::ClientCommand::decode(r1).action, 1u);
    EXPECT_TRUE(r0.done() && r1.done());
}

TEST(Packets, LoginPlayLayout) {
    // Field-by-field check of the 26.4 layout (see ClientboundLoginPacket / CommonPlayerSpawnInfo).
    const std::string_view dims[] = {"minecraft:overworld"};
    cb::Login l{};
    l.entity_id = 7;
    l.dimensions = dims;
    l.max_players = 20;
    l.view_distance = 10;
    l.simulation_distance = 8;
    l.show_death_screen = true;
    l.dimension_type = 3;
    l.dimension = "minecraft:overworld";
    l.game_mode = 1;
    l.previous_game_mode = -1;
    l.sea_level = 63;
    l.online_mode = true;
    u8 buf[256];
    const u8* end = l.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), l.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.be32(), 7u);
    EXPECT_FALSE(r.boolean());
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.str(64), "minecraft:overworld");
    EXPECT_EQ(r.varint(), 20u);
    EXPECT_EQ(r.varint(), 10u);
    EXPECT_EQ(r.varint(), 8u);
    EXPECT_FALSE(r.boolean());
    EXPECT_TRUE(r.boolean());
    EXPECT_FALSE(r.boolean());
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_EQ(r.str(64), "minecraft:overworld");
    EXPECT_EQ(r.varint(), 1u);  // game mode as VarInt
    EXPECT_EQ(r.varint(), 0u);  // no previous game mode -> optional VarInt 0
    EXPECT_FALSE(r.boolean());  // flat
    EXPECT_FALSE(r.boolean());  // no death location
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.varint(), 63u);
    EXPECT_TRUE(r.boolean());   // online mode
    EXPECT_FALSE(r.boolean());  // enforces secure chat
    EXPECT_TRUE(r.done());
}

TEST(Packets, PlayerInfoAddLayout) {
    const ProfileProperty props[] = {{"textures", "dGV4", "c2ln"}, {"plain", "v", ""}};
    u8 wire[256];
    const u8* wend = put_profile_wire(wire, Uuid{1, 2}, "Steve", props);
    ASSERT_LE(static_cast<usize>(wend - wire), profile_wire_bound("Steve", props));
    const cb::PlayerInfoEntry entries[] = {{{wire, static_cast<usize>(wend - wire)}, 1, true, 42},
                                           {{wire, static_cast<usize>(wend - wire)}, 0, false, 0}};
    const cb::PlayerInfoAdd pkt{entries};
    u8 buf[512];
    const u8* end = pkt.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), pkt.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.u8v(), 0b00011101);  // ADD_PLAYER | UPDATE_GAME_MODE | UPDATE_LISTED | UPDATE_LATENCY
    EXPECT_EQ(r.varint(), 2u);
    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(r.uuid(), (Uuid{1, 2}));
        EXPECT_EQ(r.str(16), "Steve");
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_EQ(r.str(64), "textures");
        EXPECT_EQ(r.str(64), "dGV4");
        EXPECT_TRUE(r.boolean());
        EXPECT_EQ(r.str(64), "c2ln");
        EXPECT_EQ(r.str(64), "plain");
        EXPECT_EQ(r.str(64), "v");
        EXPECT_FALSE(r.boolean());  // unsigned property: no signature string follows
        EXPECT_EQ(r.varint(), i == 0 ? 1u : 0u);
        EXPECT_EQ(r.boolean(), i == 0);
        EXPECT_EQ(r.varint(), i == 0 ? 42u : 0u);
    }
    EXPECT_TRUE(r.done());
}

// ---------------------------------------------------------------------------- entities

namespace {
std::string hex(const u8* b, const u8* e) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (; b != e; ++b) {
        out += digits[*b >> 4];
        out += digits[*b & 15];
    }
    return out;
}
template <class P>
std::string body_hex(const P& pkt) {
    u8 buf[256];
    std::memset(buf, 0xEE, sizeof buf);
    const u8* end = pkt.encode(buf);
    EXPECT_LE(static_cast<usize>(end - buf), pkt.bound());
    return hex(buf, end);
}

// LpVec3.read
void read_lp_vec3(Reader& r, double out[3]) {
    const u64 lowest = r.u8v();
    out[0] = out[1] = out[2] = 0;
    if (lowest == 0) return;
    const u64 middle = r.u8v();
    const u64 buffer = (static_cast<u64>(r.be32()) << 16) | (middle << 8) | lowest;
    u64 scale = lowest & 3;
    if (lowest & 4) scale |= static_cast<u64>(r.varint()) << 2;
    const auto unpack = [](u64 v) { return std::min(static_cast<double>(v & 32767), 32766.0) * 2.0 / 32766.0 - 1.0; };
    out[0] = unpack(buffer >> 3) * static_cast<double>(scale);
    out[1] = unpack(buffer >> 18) * static_cast<double>(scale);
    out[2] = unpack(buffer >> 33) * static_cast<double>(scale);
}
}  // namespace

TEST(Packets, EntityLayoutsAreWhatVanillaSent) {
    // Every string is a packet body (after the packet id) that a vanilla 26.3 server sent to a
    // test client watching another one - entity id 14 - join, walk, turn, sneak, jump and leave.
    namespace ed = entity_data;
    const Uuid bob{0x21b1e65c1df43fbfull, 0x94e2dfb487aa523cull};
    ASSERT_EQ(entity_type::kPlayer, 161u);  // (159 in the capture, of 26.3: the byte 9f below is a1)

    // The pairing bundle of a player that just joined, and of one that has since jumped (the
    // 0.42 is Player.jumpFromGround) and turned.
    EXPECT_EQ(body_hex(cb::AddEntity{14, bob, entity_type::kPlayer, 8.5, -60.0, 1.5, 0, 0, 0, 0, 0, 0, 0}),
              "0e21b1e65c1df43fbf94e2dfb487aa523ca1014021000000000000c04e0000000000003ff80000000000000000000000");
    EXPECT_EQ(body_hex(cb::AddEntity{14, bob, entity_type::kPlayer, 34.5, -60.0, 3.0, 0, 0.42f, 0, 0xF1, 0x75, 0x75, 0}),
              "0e21b1e65c1df43fbf94e2dfb487aa523ca1014041400000000000c04e0000000000004008000000000000f9ff7fff6b81f1757500");
    u8 e[64];
    const u8* q = cb::put_entity_byte(cb::put_entity_float(e, ed::living_entity::kHealth, 20.0f),
                                      ed::avatar::kPlayerModeCustomisation, 0x7F);
    EXPECT_EQ(body_hex(cb::SetEntityData{14, {e, static_cast<usize>(q - e)}}), "0e090341a0000010007fff");

    // Sneak: the flag, then the pose a tick later. Options: left-handed, cape off.
    q = cb::put_entity_byte(e, ed::entity::kSharedFlags, 0x02);
    EXPECT_EQ(body_hex(cb::SetEntityData{14, {e, static_cast<usize>(q - e)}}), "0e000002ff");
    q = cb::put_entity_varint(e, ed::entity::kPose, ed::serializer::kPose, pose::kCrouching);
    EXPECT_EQ(body_hex(cb::SetEntityData{14, {e, static_cast<usize>(q - e)}}), "0e061405ff");
    q = cb::put_entity_byte(cb::put_entity_varint(e, ed::avatar::kPlayerMainHand, ed::serializer::kHumanoidArm, 0),
                            ed::avatar::kPlayerModeCustomisation, 0x7E);
    EXPECT_EQ(body_hex(cb::SetEntityData{14, {e, static_cast<usize>(q - e)}}), "0e0f2a0010007eff");

    // Movement. A quarter block along x in a step of 2 ticks, on the ground; the first update of
    // an entity's life (a plain zero delta, in the air); half a block up; the largest step back.
    // (26.4 added to the captured bytes, from the jar: behind the step count of a path the boolean startImmediately, which a
    // plain delta has not; in a sync the same behind the steps, and the head's turn behind the two angles.)
    EXPECT_EQ(body_hex(cb::MoveEntityPos{14, true, 2, false, 0x0400, 0, 0}), "0e030002040000000000");
    EXPECT_EQ(body_hex(cb::MoveEntityPos{14, false, 0, false, 0, 0, 0}), "0e00000000000000");
    EXPECT_EQ(body_hex(cb::MoveEntityPos{14, false, 0, true, 0, 0, 0}), "0e00000000000000");
    EXPECT_EQ(body_hex(cb::MoveEntityPos{14, false, 2, false, 0, 0x0800, 0}), "0e020002000008000000");
    EXPECT_EQ(body_hex(cb::MoveEntityPos{14, true, 2, true, -32768, 0, 0}), "0e030102800000000000");
    EXPECT_EQ(body_hex(cb::MoveEntityPosRot{14, true, 2, false, 0, 0, 0x0400, 0x40, 0xF1}), "0e03000200000000040040f1");
    EXPECT_EQ(body_hex(cb::MoveEntityPosRot{14, true, 2, true, 0, 0, 0x0400, 0x40, 0xF1}), "0e03010200000000040040f1");
    EXPECT_EQ(body_hex(cb::MoveEntityRot{14, true, 7, 3}), "0e010703");
    EXPECT_EQ(body_hex(cb::RotateHead{14, 0x0E}), "0e0e");
    EXPECT_EQ(body_hex(cb::EntityPositionSync{14, 2, false, 8.5, -60.0, 1.5, 0.0f, 0.0f, 0.0f, true}),
              "0e01014021000000000000c04e0000000000003ff8000000000000020000000000000000000000000001");
    EXPECT_EQ(body_hex(cb::EntityPositionSync{14, 2, true, 10.5, -59.5, 3.0, 165.0f, -20.0f, 90.0f, false}),
              "0e01014025000000000000c04dc000000000004008000000000000020143250000c1a0000042b4000000");
    EXPECT_EQ(body_hex(cb::SetEntityMotion{14, 0, 0.42f, 0}), "0ef9ff7fff6b81");
    EXPECT_EQ(body_hex(cb::ProjectilePower{14, 0.1}), "0e3fb999999999999a");  // (not in the capture: from the jar's codec)
    EXPECT_EQ(body_hex(cb::RemoveEntity{14}), "010e");
    EXPECT_EQ(body_hex(cb::BundleDelimiter{}), "");

    // Not in the capture (players are living entities, their paths always have steps): the plain
    // PositionPath of everything else, type 0 and one Vec3, as PositionPath.Linear.STREAM_CODEC writes it.
    EXPECT_EQ(body_hex(cb::EntityPositionSync{300, 0, true, 8.5, -60.0, 1.5, 90.0f, 0.0f, 0.0f, false}),
              "ac02004021000000000000c04e0000000000003ff800000000000042b40000000000000000000000");
}

TEST(EntityCodec, AnglesAndDeltasAreJavas) {
    // Mth.packDegrees: the pairs the vanilla capture shows for these angles.
    EXPECT_EQ(pack_degrees(0.0f), 0);
    EXPECT_EQ(pack_degrees(10.0f), 7);
    EXPECT_EQ(pack_degrees(5.0f), 3);
    EXPECT_EQ(pack_degrees(20.0f), 0x0E);
    EXPECT_EQ(pack_degrees(90.0f), 0x40);
    EXPECT_EQ(pack_degrees(165.0f), 0x75);
    EXPECT_EQ(pack_degrees(-20.0f), 0xF1);  // floor, not truncation: -14.2 -> -15
    EXPECT_EQ(pack_degrees(-90.0f), 0xC0);
    EXPECT_EQ(pack_degrees(360.0f), 0);
    EXPECT_EQ(pack_degrees(-0.5f), 0xFF);
    for (int b = -128; b < 128; ++b) EXPECT_EQ(pack_degrees(unpack_degrees(static_cast<u8>(b))), static_cast<u8>(b)) << b;
    EXPECT_EQ(pack_degrees(std::numeric_limits<float>::quiet_NaN()), 0);  // (int) NaN is 0 in Java; no trap here either
    EXPECT_EQ(pack_degrees(1.0e30f), 0xFF);  // saturates to Integer.MAX_VALUE, whose low byte is 0xFF

    EXPECT_EQ(wrap_degrees(270.0f), -90.0f);
    EXPECT_EQ(wrap_degrees(-180.0f), -180.0f);
    EXPECT_EQ(wrap_degrees(180.0f), -180.0f);
    EXPECT_EQ(wrap_degrees(725.0f), 5.0f);
    EXPECT_EQ(wrap_degrees(-190.0f), 170.0f);

    // VecDeltaCodec.encode is Math.round(v * 4096): nearest, ties up - also below zero, and for
    // the largest double below one half, where floor(x + 0.5) would say 1.
    EXPECT_EQ(delta_units(0.25), 1024);
    EXPECT_EQ(delta_units(-60.0), -245760);
    EXPECT_EQ(delta_units(0.5 / 4096), 1);
    EXPECT_EQ(delta_units(-0.5 / 4096), 0);
    EXPECT_EQ(delta_units(1.5 / 4096), 2);
    EXPECT_EQ(delta_units(-1.5 / 4096), -1);
    EXPECT_EQ(delta_units(0.49999999999999994 / 4096), 0);
    EXPECT_EQ(delta_units(3.0e7), 122880000000ll);
    EXPECT_TRUE(delta_fits(32767, -32768, 0));
    EXPECT_FALSE(delta_fits(32768, 0, 0));
    EXPECT_FALSE(delta_fits(0, -32769, 0));
    EXPECT_FALSE(delta_fits(0, 0, 1ll << 40));
}

TEST(EntityCodec, LpVec3) {
    const auto enc = [](double x, double y, double z) {
        u8 buf[32];
        std::memset(buf, 0xEE, sizeof buf);
        const u8* end = put_lp_vec3(buf, x, y, z);
        EXPECT_LE(end - buf, static_cast<std::ptrdiff_t>(kLpVec3MaxBytes));
        return std::vector<u8>(static_cast<const u8*>(buf), end);
    };
    EXPECT_EQ(enc(0, 0, 0), (std::vector<u8>{0}));
    EXPECT_EQ(enc(1e-5, -2e-5, 3e-5), (std::vector<u8>{0}));  // below LpVec3.ABS_MIN_VALUE on every axis
    EXPECT_EQ(enc(std::numeric_limits<double>::quiet_NaN(), 0, 0), (std::vector<u8>{0}));
    const std::vector<u8> jump = enc(0, 0.42f, 0);
    EXPECT_EQ(hex(jump.data(), jump.data() + jump.size()), "f9ff7fff6b81");  // from the vanilla capture

    // Whatever goes in comes out of vanilla's reader within one 15-bit step of the scale.
    std::mt19937 rng(17);
    for (int i = 0; i < 20000; ++i) {
        const double mag = std::pow(10.0, static_cast<double>(rng() % 90) / 10.0 - 4.0);  // 1e-4 .. 1e5
        const double v[3] = {(static_cast<double>(rng() % 2001) - 1000.0) / 1000.0 * mag,
                             (static_cast<double>(rng() % 2001) - 1000.0) / 1000.0 * mag,
                             (static_cast<double>(rng() % 2001) - 1000.0) / 1000.0 * mag};
        const std::vector<u8> bytes = enc(v[0], v[1], v[2]);
        Reader r(bytes.data(), bytes.size());
        double out[3];
        read_lp_vec3(r, out);
        ASSERT_TRUE(r.done()) << i;
        const double longest = std::max({std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2])});
        const double step = longest < 3.051944088384301E-5 ? 3.1e-5 : std::ceil(longest) / 32766.0 * 1.001;
        for (int a = 0; a < 3; ++a) ASSERT_NEAR(out[a], v[a], step) << i;
        ASSERT_EQ(bytes.size() > 6, std::ceil(longest) > 3)
            << "the scale spills into a VarInt exactly when it needs more than two bits";
    }
    // The clamp: nothing larger than LpVec3.ABS_MAX_VALUE leaves, whatever comes in.
    const std::vector<u8> huge = enc(1e300, -1e300, 0);
    Reader r(huge.data(), huge.size());
    double out[3];
    read_lp_vec3(r, out);
    EXPECT_TRUE(r.done());
    EXPECT_NEAR(out[0], 1.7179869183E10, 1.0e6);
    EXPECT_NEAR(out[1], -1.7179869183E10, 1.0e6);
}

TEST(Packets, TeleportEntityLayout) {
    // ClientboundTeleportEntityPacket.STREAM_CODEC: VAR_INT id, PositionMoveRotation.STREAM_CODEC
    // (Vec3 position, Vec3 deltaMovement, FLOAT yRot, FLOAT xRot), Relative.SET_STREAM_CODEC (an
    // INT of bits), BOOL onGround.
    const cb::TeleportEntity t{300, 8.5, -57.0, -1000.25, 0.125, -0.0784, 0.0, 90.0f, -45.0f, 0, true};
    u8 buf[96];
    const u8* end = t.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), t.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.f64(), 8.5);
    EXPECT_EQ(r.f64(), -57.0);
    EXPECT_EQ(r.f64(), -1000.25);
    EXPECT_EQ(r.f64(), 0.125);
    EXPECT_EQ(r.f64(), -0.0784);
    EXPECT_EQ(r.f64(), 0.0);
    EXPECT_EQ(r.f32(), 90.0f);
    EXPECT_EQ(r.f32(), -45.0f);
    EXPECT_EQ(r.be32(), 0u);  // no Relative: everything is absolute
    EXPECT_TRUE(r.boolean());
    EXPECT_TRUE(r.done());
}

TEST(Packets, UpdateAttributesLayout) {
    // ClientboundUpdateAttributesPacket.STREAM_CODEC: VAR_INT entity, then AttributeSnapshot as
    // list(128) - the attribute (holderRegistry: a VarInt registry id), DOUBLE base, a collection of
    // (Identifier id, DOUBLE amount, AttributeModifier.Operation by its id).
    u8 entries[160];
    u8* p = cb::put_attribute(entries, 26, 0.10000000149011612, 1);  // movement_speed, with one modifier
    p = cb::put_attribute_modifier(p, "minecraft:sprinting", 0.30000001192092896, 2);
    p = cb::put_attribute(p, 130, -7.25, 0);  // (an id of two bytes: the registry has fewer, the layout does not care)
    const cb::UpdateAttributes u{300, 2, {entries, static_cast<usize>(p - entries)}};
    u8 buf[200];
    const u8* end = u.encode(buf);
    ASSERT_EQ(static_cast<usize>(end - buf), u.bound());  // exact: a small one gets a frame length of one byte
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_EQ(r.varint(), 26u);
    EXPECT_EQ(r.f64(), 0.10000000149011612);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.str(64), "minecraft:sprinting");
    EXPECT_EQ(r.f64(), 0.30000001192092896);
    EXPECT_EQ(r.varint(), 2u);  // add_multiplied_total
    EXPECT_EQ(r.varint(), 130u);
    EXPECT_EQ(r.f64(), -7.25);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());
    EXPECT_LE(static_cast<usize>(p - entries), 2 * cb::kAttributeBound + cb::attribute_modifier_bound("minecraft:sprinting"));
    // What a player is told when it starts to sprint: 45 bytes, and with the packet's id under 126.
    const cb::UpdateAttributes one{7, 1, {entries, 39}};
    EXPECT_EQ(one.bound(), 41u);
}

TEST(Packets, PlayerLookAtLayout) {
    // ClientboundPlayerLookAtPacket.write: writeEnum fromAnchor, three doubles, writeBoolean
    // atEntity, and only then writeVarInt entity, writeEnum toAnchor.
    u8 buf[48];
    const cb::PlayerLookAt at{0, 8.5, -57.0, -1000.25};
    const u8* end = at.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), at.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.varint(), 0u);  // FEET
    EXPECT_EQ(r.f64(), 8.5);
    EXPECT_EQ(r.f64(), -57.0);
    EXPECT_EQ(r.f64(), -1000.25);
    EXPECT_FALSE(r.boolean());
    EXPECT_TRUE(r.done());

    const cb::PlayerLookAt to{0, 1.0, 2.62, 3.0, true, 300, 1};
    end = to.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), to.bound());
    Reader e(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(e.varint(), 0u);
    EXPECT_EQ(e.f64(), 1.0);
    EXPECT_EQ(e.f64(), 2.62);
    EXPECT_EQ(e.f64(), 3.0);
    EXPECT_TRUE(e.boolean());
    EXPECT_EQ(e.varint(), 300u);
    EXPECT_EQ(e.varint(), 1u);  // EYES
    EXPECT_TRUE(e.done());
}

TEST(Packets, PlayerCommandAndMoveStatus) {
    u8 buf[16];
    const u8* end = put_varint(put_varint(put_varint(buf, 300), sb::PlayerCommand::kStartSprinting), 0);
    Reader r(buf, static_cast<usize>(end - buf));
    const auto c = sb::PlayerCommand::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(c.entity_id, 300u);
    EXPECT_EQ(c.action, 1u);  // START_SPRINTING: what the vanilla client's sprint key sent
    end = put_varint(put_varint(put_varint(buf, 1), sb::PlayerCommand::kActionCount), 0);
    Reader bad(buf, static_cast<usize>(end - buf));
    sb::PlayerCommand::decode(bad);
    EXPECT_FALSE(bad.ok);

    const u8 flags[] = {3};
    Reader s(flags, 1);
    const auto m = sb::MovePlayer::decode_status(s);
    EXPECT_TRUE(s.done());
    EXPECT_TRUE(m.flags & sb::MovePlayer::kOnGround);
    EXPECT_TRUE(m.flags & sb::MovePlayer::kHorizontalCollision);
}

TEST(Packets, InventoryLayoutsAreWhatVanillaSent) {
    // Every string is a packet body (after the packet id) that a vanilla 26.3 server sent while a
    // test client - entity 15 - filled its creative inventory, wore things, swapped hands,
    // dropped items, picked them up and clicked through its menu, with entity 13 watching
    // (tools/vanilla/inventory_probe.py). Item ids: stone 1, dirt 55, elytra 974, diamond helmet
    // 1084, shield 1446.
    const ItemView none{}, stone64{64, 1, {}}, helmet{1, 1084, {}}, shield{1, 1446, {}};

    // What an entity holds and wears. One slot; an emptied hand; three slots emptied in one tick.
    cb::EquipmentEntry one[] = {{0, stone64}};
    EXPECT_EQ(body_hex(cb::SetEquipment{15, one}), "0f0040010000");
    one[0] = {5, helmet};
    EXPECT_EQ(body_hex(cb::SetEquipment{15, one}), "0f0501bc080000");
    one[0] = {1, shield};
    EXPECT_EQ(body_hex(cb::SetEquipment{15, one}), "0f0101a60b0000");
    one[0] = {0, none};
    EXPECT_EQ(body_hex(cb::SetEquipment{15, one}), "0f0000");
    const cb::EquipmentEntry three[] = {{0, none}, {1, none}, {4, none}};
    EXPECT_EQ(body_hex(cb::SetEquipment{15, three}), "0f800081000400");
    EXPECT_EQ(body_hex(cb::EntityEvent{15, cb::EntityEvent::kSwapHands}), "0000000f37");
    // The arm swing of entity 15 dropping an item: main hand, SwingAnimation.DEFAULT (a whack of
    // 6 ticks). Then entity 14 (tools/vanilla/swing_probe.py) placing a block with the off hand,
    // and punching with a wooden spear in hand: a stab of 13 ticks.
    EXPECT_EQ(body_hex(cb::SwingAnimation{15, cb::SwingAnimation::kMainHand, {}}), "0f000106");
    EXPECT_EQ(body_hex(cb::SwingAnimation{14, cb::SwingAnimation::kOffHand, {}}), "0e010106");
    EXPECT_EQ(body_hex(cb::SwingAnimation{14, cb::SwingAnimation::kMainHand, {swing_animation::kStab, 13}}), "0e00020d");
    // `/swing @s offhand none 2147483647` (SwingCommand): the duration is any int of a TimeArgument, a VarInt of five bytes.
    {
        const cb::SwingAnimation longest{300, cb::SwingAnimation::kOffHand, {swing_animation::kNone, 2147483647u}};
        EXPECT_EQ(body_hex(longest), "ac020100ffffffff07");
        u8 raw[32];
        EXPECT_LE(static_cast<usize>(longest.encode(raw) - raw), longest.bound());
    }
    // The helmet going on, heard at (6.5, -60, -9.5): sound 68 is item.armor.equip_diamond.
    EXPECT_EQ(body_hex(cb::Sound{68, cb::Sound::kSourcePlayers, 6.5, -60.0, -9.5, 1.0f, 1.0f, 0x8442a8901f6def28ull}),
              "450700000034fffffe20ffffffb43f8000003f8000008442a8901f6def28");
    // A sound that is an entity's (ClientboundSoundEntityPacket): the holder (id + 1), the source, the entity's id
    // as a VarInt, volume, pitch, seed - field by field.
    {
        const cb::SoundEntity pkt{718, cb::Sound::kSourceBlocks, 300, 1.0f, 0.5f, 0x0102030405060708ull};
        u8 raw[64];
        const u8* end = pkt.encode(raw);
        EXPECT_LE(static_cast<usize>(end - raw), pkt.bound());
        Reader r(raw, static_cast<usize>(end - raw));
        EXPECT_EQ(r.varint(), 719u);
        EXPECT_EQ(r.varint(), cb::Sound::kSourceBlocks);
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.f32(), 1.0f);
        EXPECT_EQ(r.f32(), 0.5f);
        EXPECT_EQ(r.be64(), 0x0102030405060708ull);
        EXPECT_TRUE(r.done());
    }

    // An item on the ground: its stack as entity data (accessor 8, serializer 7), and being taken.
    u8 e[64];
    const u8* q = cb::put_entity_item(e, entity_data::item_entity::kItem, ItemView{1, 1, {}});
    EXPECT_EQ(body_hex(cb::SetEntityData{16, {e, static_cast<usize>(q - e)}}), "10080701010000ff");
    EXPECT_EQ(body_hex(cb::TakeItemEntity{19, 15, 64}), "130f40");
    // Ours alone, by the same rules: an entity that does not fall says so (accessor 5, a boolean).
    q = cb::put_entity_item(cb::put_entity_bool(e, entity_data::entity::kNoGravity, true), entity_data::item_entity::kItem,
                            stone64);
    EXPECT_EQ(body_hex(cb::SetEntityData{16, {e, static_cast<usize>(q - e)}}), "10050801080740010000ff");

    // The menu. Slot packets carry the container id (0), a state id, the slot and the stack.
    EXPECT_EQ(body_hex(cb::ContainerSetSlot{0, 2, 36, shield}), "0002002401a60b0000");
    EXPECT_EQ(body_hex(cb::ContainerSetSlot{0, 3, 45, stone64}), "0003002d40010000");
    EXPECT_EQ(body_hex(cb::ContainerSetSlot{0, 8, 9, none}), "0008000900");
    EXPECT_EQ(body_hex(cb::SetCursorItem{ItemView{10, 1, {}}}), "0a010000");
    EXPECT_EQ(body_hex(cb::SetCursorItem{ItemView{5, 55, {}}}), "05370000");
    EXPECT_EQ(body_hex(cb::SetPlayerInventory{10, ItemView{20, 1, {}}}), "0a14010000");
    EXPECT_EQ(body_hex(cb::SetPlayerInventory{11, ItemView{7, 55, {}}}), "0b07370000");
    // All 46 slots, then the cursor: state 14; 5 stone in slot 10, 7 in 12, a chestplate in 13,
    // 4 pumpkins in 14, 5 stone in 20, 63 stone on the cursor.
    ItemView slots[46];
    slots[10] = {5, 1, {}};
    slots[12] = {7, 1, {}};
    slots[13] = {1, 1081, {}};
    slots[14] = {4, 431, {}};
    slots[20] = {5, 1, {}};
    EXPECT_EQ(
        body_hex(cb::ContainerSetContent{0, 14, slots, ItemView{63, 1, {}}}),
        "000e2e0000000000000000000005010000000701000001b908000004af0300000000000000050100000000000000000000000000000000000000"
        "00000000000000003f010000");
    EXPECT_EQ(body_hex(cb::SetHeldSlot{3}), "03");

    // A stack with components keeps them as they stand in its patch.
    const u8 patch[] = {0x01, 0x00, 0x03, 0xAC, 0x02};  // one added (damage = 300), none removed
    EXPECT_EQ(body_hex(cb::SetCursorItem{ItemView{1, 1084, patch}}), "01bc08010003ac02");
    EXPECT_EQ(item_bound(ItemView{1, 1084, patch}), 8u);
    EXPECT_EQ(item_bound(none), 1u);
}

TEST(Packets, ContainerAndExplosionLayoutsAreWhatVanillaSent) {
    // Packet bodies a vanilla 26.3 server sent while a test client opened a chest, a double chest,
    // a crafting table and a furnace, and lit a TNT four blocks away (tools/vanilla/container_probe.py).
    // A title is a text component: the tag {translate: "container.chest"}.
    const auto title = [](std::string_view key) {
        std::vector<u8> t = {
            0x0a, 0x08, 0x00, 0x09, 't', 'r', 'a', 'n', 's', 'l', 'a', 't', 'e', 0x00, static_cast<u8>(key.size())};
        t.insert(t.end(), key.begin(), key.end());
        t.push_back(0x00);
        return t;
    };
    const std::vector<u8> chest = title("container.chest"), furnace = title("container.furnace");
    EXPECT_EQ(body_hex(cb::OpenScreen{1, 2, chest}),
              "01020a0800097472616e736c617465000f636f6e7461696e65722e636865737400");  // generic_9x3
    EXPECT_EQ(body_hex(cb::OpenScreen{4, 14, furnace}), "040e0a0800097472616e736c6174650011636f6e7461696e65722e6675726e61636500");
    EXPECT_EQ(body_hex(cb::ContainerSetData{4, 3, 200}), "04000300c8");  // the furnace's cooking total
    // mount_screen_open (from the jar, sent by no probe yet): two VarInts, and whose screen it is as four bytes.
    EXPECT_EQ(body_hex(cb::MountScreenOpen{5, 0, 300}), "05000000012c");
    EXPECT_EQ(body_hex(cb::MountScreenOpen{100, 5, 70000}), "640500011170");
    EXPECT_EQ(body_hex(cb::ContainerSetData{4, 0, 0}), "0400000000");
    EXPECT_EQ(body_hex(cb::ContainerClose{2}), "02");
    // A chest's lid at (4, -60, -13): event 1, one opener; block 245 is minecraft:chest.
    EXPECT_EQ(body_hex(cb::BlockEvent{4, -60, -13, 1, 1, 245}), "0000013fffff3fc40101f501");

    // The explosion, field by field - and written back from what was read. (Captured of 26.3, and made over by hand into what
    // the jar of 26.4 says: ClientboundExplodePacket.STREAM_CODEC has no push and no "play the sound" any more, a boolean in
    // front of the particle and of the sound, and the sound is another number now: 501.)
    const std::string sent =
        "401143ebc8a5453fc04df828f5c00000c0252bbdcdc4144240800000000002ac"
        "011d01f603"
        "02453f0000003f80000001483f8000003f80000001";
    std::vector<u8> raw;
    for (usize i = 0; i < sent.size(); i += 2) raw.push_back(static_cast<u8>(std::stoi(sent.substr(i, 2), nullptr, 16)));
    Reader r(raw.data(), raw.size());
    cb::Explode e{};
    e.x = r.f64(), e.y = r.f64(), e.z = r.f64();
    EXPECT_DOUBLE_EQ(e.y, -60.0 + static_cast<double>(0.98f) * 0.0625);  // a sixteenth of a TNT's height above the ground
    e.radius = r.f32();
    EXPECT_EQ(e.radius, 4.0f);
    e.block_count = static_cast<i32>(r.be32());
    EXPECT_EQ(e.block_count, 684);
    ASSERT_TRUE(r.boolean());
    e.particle = r.varint();
    EXPECT_EQ(e.particle, 29u);  // explosion_emitter
    ASSERT_TRUE(r.boolean());
    e.sound = r.varint() - 1;  // a holder
    EXPECT_EQ(e.sound, 501u);  // entity.generic.explode
    cb::ExplosionParticle particles[2];
    ASSERT_EQ(r.varint(), 2u);  // Level.DEFAULT_EXPLOSION_BLOCK_PARTICLES
    for (cb::ExplosionParticle& b : particles) {
        b.particle = r.varint();
        b.scaling = r.f32();
        b.speed = r.f32();
        b.weight = r.varint();
    }
    EXPECT_EQ(particles[0].particle, 69u);  // poof, half size
    EXPECT_EQ(particles[0].scaling, 0.5f);
    EXPECT_EQ(particles[1].particle, 72u);  // smoke
    EXPECT_EQ(particles[1].weight, 1u);
    e.block_particles = particles;
    EXPECT_TRUE(r.done());
    EXPECT_EQ(body_hex(e), sent);

    // One that nobody hears (what blew up is silent), and one that has no cloud of its own either.
    e.sound = cb::Explode::kNothing;
    EXPECT_EQ(body_hex(e),
              "401143ebc8a5453fc04df828f5c00000c0252bbdcdc4144240800000000002ac"
              "011d00"
              "02453f0000003f80000001483f8000003f80000001");
    e.particle = cb::Explode::kNothing;
    e.block_particles = {};
    EXPECT_EQ(body_hex(e), "401143ebc8a5453fc04df828f5c00000c0252bbdcdc4144240800000000002ac000000");

    // One of an enchantment of a data pack (ExplodeEffect): particles with options, as whoever read them made them - `dust`, a
    // colour and a scale. (A sound of the pack's own: PackVoices.)
    const u8 dust[] = {21, 0xFF, 0x00, 0x80, 0x40, 0x3F, 0x80, 0x00, 0x00};
    e = {};
    e.x = 1.0, e.y = 2.0, e.z = -1.0, e.radius = 2.0f, e.block_count = 3;
    e.made = dust;
    e.sound = 501;
    const cb::ExplosionParticle mixed[] = {{0, 1.0f, 0.5f, 300, dust}, {69, 0.5f, 1.0f, 1}};
    e.block_particles = mixed;
    EXPECT_EQ(body_hex(e),
              "3ff00000000000004000000000000000bff0000000000000"
              "40000000"
              "00000003"
              "0115ff0080403f800000"
              "01f603"
              "02"
              "15ff0080403f800000"
              "3f8000003f000000ac02"
              "453f0000003f80000001");
}

// ServerboundChunkBatchReceivedPacket: one float, how many chunks a tick the client would like.
TEST(Packets, BlockUpdateLayoutsAreTheJars) {
    // ClientboundLevelEventPacket.write: writeInt(type), writeBlockPos, writeInt(data), writeBoolean(global).
    // A torch (state 4926) breaking at (4, -60, -13): event 2001.
    // ClientboundBlockDestructionPacket.write: writeVarInt(id), writeBlockPos, writeByte(progress).
    // Entity 300 at stage 7 of the same block; -1 - no cracks - is the byte 0xFF, and a stage past
    // a byte (ServerPlayerGameMode's delayed destroy counts in ticks) is its low eight bits.
    {
        const cb::BlockDestruction cracks{300, 4, -60, -13, 7};
        u8 buf[32];
        const usize n = static_cast<usize>(cracks.encode(buf) - buf);
        EXPECT_LE(n, cracks.bound());
        Reader r(buf, n);
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.be64(), pack_block_pos(4, -60, -13));
        EXPECT_EQ(r.u8v(), 7u);
        EXPECT_TRUE(r.done());
        EXPECT_EQ(body_hex(cracks),
                  "ac02"
                  "0000013fffff3fc4"
                  "07");
        EXPECT_EQ(body_hex(cb::BlockDestruction{1, 4, -60, -13, cb::BlockDestruction::kNone}),
                  "01"
                  "0000013fffff3fc4"
                  "ff");
        EXPECT_EQ(body_hex(cb::BlockDestruction{1, 4, -60, -13, 0x10A}),
                  "01"
                  "0000013fffff3fc4"
                  "0a");
    }
    const std::string event = body_hex(cb::LevelEvent{2001, 4, -60, -13, 4926, false});
    EXPECT_EQ(event,
              "000007d1"
              "0000013fffff3fc4"
              "0000133e"
              "00");
    std::vector<u8> raw;
    for (usize i = 0; i < event.size(); i += 2) raw.push_back(static_cast<u8>(std::stoi(event.substr(i, 2), nullptr, 16)));
    Reader r(raw.data(), raw.size());
    EXPECT_EQ(r.be32(), 2001u);
    const BlockPos pos = unpack_block_pos(r.be64());
    EXPECT_EQ(pos.x, 4);
    EXPECT_EQ(pos.y, -60);
    EXPECT_EQ(pos.z, -13);
    EXPECT_EQ(r.be32(), 4926u);
    EXPECT_FALSE(r.boolean());
    EXPECT_TRUE(r.done());
    // ClientboundAddTransientBlockPacket: BlockPos, then the state as a VarInt - block_update's layout.
    EXPECT_EQ(body_hex(cb::AddTransientBlock{4, -60, -13, 121}), body_hex(cb::BlockUpdate{4, -60, -13, 121}));
    EXPECT_EQ(body_hex(cb::AddTransientBlock{4, -60, -13, 4926}),
              "0000013fffff3fc4"
              "be26");
    // FallingBlockEntity.DATA_START_POS: accessor 8, serializer 10 (BLOCK_POS), the position as a long.
    u8 entry[16];
    const u8* end = cb::put_entity_block_pos(entry, entity_data::falling_block::kStartPos, pack_block_pos(4, -60, -13));
    ASSERT_EQ(end - entry, 10);
    EXPECT_EQ(entry[0], 8);
    EXPECT_EQ(entry[1], 10);
    EXPECT_EQ(load_be64(entry + 2), 0x0000013fffff3fc4ull);
    // LivingEntity.SLEEPING_POS_ID: accessor 14, serializer 11 (OPTIONAL_BLOCK_POS) - whether there is one, then the long.
    end = cb::put_entity_optional_block_pos(entry, entity_data::living_entity::kSleepingPos, true, pack_block_pos(4, -60, -13));
    ASSERT_EQ(end - entry, 11);
    EXPECT_EQ(entry[0], 14);
    EXPECT_EQ(entry[1], 11);
    EXPECT_EQ(entry[2], 1);
    EXPECT_EQ(load_be64(entry + 3), 0x0000013fffff3fc4ull);
    end = cb::put_entity_optional_block_pos(entry, entity_data::living_entity::kSleepingPos, false, 0);
    ASSERT_EQ(end - entry, 3);
    EXPECT_EQ(entry[2], 0);
    // Villager.DATA_VILLAGER_DATA: accessor 19, serializer 18 (VILLAGER_DATA) - the kind, the trade and the level, a VarInt
    // each: a desert's nitwit (0, 11) of the first level, and one of a level no villager reaches (a zombie's, behind what 26.4
    // has of its frostbite: 21).
    end = cb::put_entity_villager_data(entry, entity_data::villager::kVillagerData, 0, 11, 1);
    EXPECT_EQ(std::vector<u8>(entry, const_cast<u8*>(end)), (std::vector<u8>{19, 18, 0, 11, 1}));
    end = cb::put_entity_villager_data(entry, entity_data::zombie_villager::kVillagerData, 6, 14, 300);
    EXPECT_EQ(std::vector<u8>(entry, const_cast<u8*>(end)), (std::vector<u8>{21, 18, 6, 14, 0xAC, 0x02}));
    // A falling block's add_entity carries its block state where other entities carry 0.
    const std::string add = body_hex(cb::AddEntity{7, {1, 2}, entity_type::kFallingBlock, 0.5, 70.0, 0.5, 0, 0, 0, 0, 0, 0, 121});
    EXPECT_EQ(add.substr(add.size() - 2), "79");
}

TEST(Packets, TickingLayoutsAreTheJars) {
    // ClientboundTickingStatePacket.write: writeFloat(tickRate), writeBoolean(isFrozen).
    EXPECT_EQ(body_hex(cb::TickingState{20.0f, false}),
              "41a00000"
              "00");
    const std::string state = body_hex(cb::TickingState{100.0f, true});
    std::vector<u8> raw;
    for (usize i = 0; i < state.size(); i += 2) raw.push_back(static_cast<u8>(std::stoi(state.substr(i, 2), nullptr, 16)));
    Reader r(raw.data(), raw.size());
    EXPECT_EQ(r.f32(), 100.0f);
    EXPECT_TRUE(r.boolean());
    EXPECT_TRUE(r.done());
    // ClientboundTickingStepPacket.write: writeVarInt(tickSteps).
    EXPECT_EQ(body_hex(cb::TickingStep{0}), "00");
    EXPECT_EQ(body_hex(cb::TickingStep{300}), "ac02");
}

TEST(Packets, BorderLayoutsAreTheJars) {
    // ClientboundInitializeBorderPacket.write: writeDouble x 4 (newCenterX, newCenterZ, oldSize, newSize),
    // writeVarLong(lerpTime), writeVarInt x 3 (newAbsoluteMaxSize, warningBlocks, warningTime).
    const std::string whole = body_hex(cb::InitializeBorder{1.5, -2.0, 100.0, 50.0, 300, 29999984, 5, 300});
    EXPECT_EQ(whole,
              "3ff8000000000000"
              "c000000000000000"
              "4059000000000000"
              "4049000000000000"
              "ac02"
              "f086a70e"
              "05"
              "ac02");
    // The longest there is fits what it says it may take.
    const cb::InitializeBorder longest{0, 0, 0, 0, INT64_MAX, 29999984, INT32_MAX, INT32_MAX};
    EXPECT_LE(body_hex(longest).size() / 2, longest.bound());
    // ClientboundSetBorderCenterPacket: two doubles; LerpSize: two and a VarLong; Size: one; WarningDelay, WarningDistance: a
    // VarInt.
    EXPECT_EQ(body_hex(cb::SetBorderCenter{1.5, -2.0}),
              "3ff8000000000000"
              "c000000000000000");
    EXPECT_EQ(body_hex(cb::SetBorderLerpSize{100.0, 50.0, 300}),
              "4059000000000000"
              "4049000000000000"
              "ac02");
    EXPECT_EQ(body_hex(cb::SetBorderSize{100.0}), "4059000000000000");
    EXPECT_EQ(body_hex(cb::SetBorderWarningDelay{300}), "ac02");
    EXPECT_EQ(body_hex(cb::SetBorderWarningDistance{5}), "05");
}

TEST(Packets, BossEventLayoutsAreTheJars) {
    using cb::BossEvent;
    const Uuid id{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    const std::vector<u8> name = {8, 0, 2, 'h', 'i'};  // a string tag without a name: "hi"
    u8 buf[128];
    // What every operation begins with: ClientboundBossEventPacket.write - writeUUID(id), writeEnum(operation.getType()).
    const auto body = [&](const BossEvent& e, u32 type) {
        u8* end = e.encode(buf);
        EXPECT_LE(static_cast<usize>(end - buf), e.bound());
        Reader r(buf, static_cast<usize>(end - buf));
        EXPECT_EQ(r.uuid(), id);
        EXPECT_EQ(r.varint(), type);
        return r;
    };
    const auto named = [&](Reader& r) {
        for (const u8 b : name) EXPECT_EQ(r.u8v(), b);
    };
    {  // AddOperation.write: the name, writeFloat(progress), writeEnum(color), writeEnum(overlay), writeByte(encodeProperties)
        Reader r = body({id, BossEvent::kAdd, name, 0.25f, 6, 4, BossEvent::kDarken | BossEvent::kFog}, 0);
        named(r);
        EXPECT_EQ(r.f32(), 0.25f);
        EXPECT_EQ(r.varint(), 6u);
        EXPECT_EQ(r.varint(), 4u);
        EXPECT_EQ(r.u8v(), 5);
        EXPECT_TRUE(r.done());
    }
    // What the others do not say is not written, whatever stands in the struct.
    const auto of = [&](BossEvent::Operation operation) {
        return BossEvent{id, operation, name, 0.75f, 3, 2, BossEvent::kMusic};
    };
    EXPECT_TRUE(body(of(BossEvent::kRemove), 1).done());
    {
        Reader r = body(of(BossEvent::kProgress), 2);
        EXPECT_EQ(r.f32(), 0.75f);
        EXPECT_TRUE(r.done());
    }
    {
        Reader r = body(of(BossEvent::kName), 3);
        named(r);
        EXPECT_TRUE(r.done());
    }
    {
        Reader r = body(of(BossEvent::kStyle), 4);
        EXPECT_EQ(r.varint(), 3u);
        EXPECT_EQ(r.varint(), 2u);
        EXPECT_TRUE(r.done());
    }
    {
        Reader r = body(of(BossEvent::kProperties), 5);
        EXPECT_EQ(r.u8v(), 2);
        EXPECT_TRUE(r.done());
    }
}

TEST(Packets, SignLayoutsAreTheJars) {
    // ClientboundOpenSignEditorPacket: BlockPos, SignTextSlot (ByteBufCodecs.idMapper: 0 the back, 1 the front).
    EXPECT_EQ(body_hex(cb::OpenSignEditor{4, -60, -13, true}),
              "0000013fffff3fc4"
              "01");
    EXPECT_EQ(body_hex(cb::OpenSignEditor{4, -60, -13, false}),
              "0000013fffff3fc4"
              "00");
    // ClientboundBlockEntityDataPacket: BlockPos, the block entity's type (a registry id), its
    // update tag in the network form. Here {w:1b}.
    const u8 tag[] = {0x0A, 0x01, 0x00, 0x01, 'w', 0x01, 0x00};
    EXPECT_EQ(body_hex(cb::BlockEntityData{4, -60, -13, 7, tag}),
              "0000013fffff3fc4"
              "07"
              "0a010001770100");
    // ServerboundSignUpdatePacket: BlockPos, four strings - a fixedSizeList, which has no
    // count - and the SignTextSlot.
    const u8 body[] = {0x00, 0x00, 0x01, 0x3f, 0xff, 0xff, 0x3f, 0xc4, 2, 'h', 'i', 0, 1, 'x', 0, 1};
    Reader r(body, sizeof body);
    const sb::SignUpdate u = sb::SignUpdate::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(u.pos.x, 4);
    EXPECT_EQ(u.pos.y, -60);
    EXPECT_EQ(u.pos.z, -13);
    EXPECT_EQ(u.lines[0], "hi");
    EXPECT_EQ(u.lines[1], "");
    EXPECT_EQ(u.lines[2], "x");
    EXPECT_EQ(u.lines[3], "");
    EXPECT_TRUE(u.front);
    // The slot is an id by ByIdMap ... ZERO: anything but 1 is the first one, the back.
    u8 back[sizeof body];
    std::memcpy(back, body, sizeof body);
    back[sizeof body - 1] = 7;
    Reader rb(back, sizeof back);
    EXPECT_FALSE(sb::SignUpdate::decode(rb).front);
    // A line is at most 384 characters, of three bytes at the most each.
    const auto takes = [&](std::string_view line) {
        std::vector<u8> v(body, body + 8);
        v.push_back(static_cast<u8>((line.size() & 0x7F) | 0x80));
        v.push_back(static_cast<u8>(line.size() >> 7));
        v.insert(v.end(), line.begin(), line.end());
        v.insert(v.end(), {0, 0, 0, 1});
        Reader of_line(v.data(), v.size());
        sb::SignUpdate::decode(of_line);
        return of_line.done();
    };
    std::string wide;
    for (u32 i = 0; i < 384; ++i) wide += "\xE2\x82\xAC";
    EXPECT_TRUE(takes(std::string(384, 'a')));
    EXPECT_TRUE(takes(wide));
    EXPECT_FALSE(takes(std::string(385, 'a')));
    EXPECT_FALSE(takes(std::string(384 * 3, 'a')));
    EXPECT_FALSE(takes(wide + "a"));
}

TEST(Packets, UseItemAndPickItemFromEntityLayouts) {
    // ServerboundUseItemPacket: InteractionHand (VarInt), sequence (VarInt), yRot, xRot (floats).
    const u8 use[] = {0x01, 0xAC, 0x02, 0x42, 0xB4, 0x00, 0x00, 0xC1, 0xA0, 0x00, 0x00};  // off hand, 300, 90f, -20f
    Reader r(use, sizeof use);
    const auto u = sb::UseItem::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(u.hand, 1u);
    EXPECT_EQ(u.sequence, 300);
    EXPECT_EQ(u.yaw, 90.0f);
    EXPECT_EQ(u.pitch, -20.0f);
    const u8 other_hand[] = {0x07, 0x00, 0, 0, 0, 0, 0, 0, 0, 0};  // a hand there is none of: the main one (ByIdMap ZERO)
    Reader rh(other_hand, sizeof other_hand);
    EXPECT_EQ(sb::UseItem::decode(rh).hand, 0u);
    EXPECT_TRUE(rh.done());
    Reader cut(use, sizeof use - 1);
    sb::UseItem::decode(cut);
    EXPECT_FALSE(cut.ok);

    // ServerboundPickItemFromEntityPacket: the entity's id (VarInt), includeData (bool).
    const u8 pick[] = {0x96, 0x01, 0x01};  // 150, with ctrl
    Reader rp(pick, sizeof pick);
    const auto p = sb::PickItemFromEntity::decode(rp);
    EXPECT_TRUE(rp.done());
    EXPECT_EQ(p.id, 150);
    EXPECT_TRUE(p.include_data);
    Reader rc(pick, 2);
    sb::PickItemFromEntity::decode(rc);
    EXPECT_FALSE(rc.ok);
}

// A hit (26.3): ServerboundAttackPacket is the entity's id alone; ServerboundInteractPacket the id, the
// hand, where on the entity (Vec3.LP_STREAM_CODEC) and the secondary action. ClientboundAnimatePacket:
// writeVarInt(id), writeByte(action). ClientboundLevelParticlesPacket: the particle first, two booleans, the
// place as doubles, six floats, the count as a VarInt, the RandomizationType.
TEST(Packets, AttackInteractAnimateAndParticlesLayouts) {
    const u8 attack[] = {0xAC, 0x02};
    Reader ra(attack, sizeof attack);
    EXPECT_EQ(sb::Attack::decode(ra).id, 300);
    EXPECT_TRUE(ra.done());

    // (0.5, 1, -0.25) packed by hand: scale 1, fractions 24575, 32766, 12287.
    const u8 interact[] = {0x96, 0x01, 0x01, 0xF9, 0xFF, 0x5F, 0xFF, 0xFF, 0xFA, 0x01};
    Reader ri(interact, sizeof interact);
    const auto i = sb::Interact::decode(ri);
    EXPECT_TRUE(ri.done());
    EXPECT_EQ(i.id, 150);
    EXPECT_EQ(i.hand, 1u);
    EXPECT_EQ(i.x, 0.5000305194408838);
    EXPECT_EQ(i.y, 1.0);
    EXPECT_EQ(i.z, -0.2500152597204419);
    EXPECT_TRUE(i.secondary);
    // (9, 0, -4.5): a scale of 9 does not fit its two bits, and the rest of it follows as a VarInt.
    const u8 far_off[] = {0x05, 0x00, 0xF5, 0xFF, 0x40, 0x00, 0xFF, 0xFF, 0x02, 0x00};
    Reader rf(far_off, sizeof far_off);
    const auto f = sb::Interact::decode(rf);
    EXPECT_TRUE(rf.done());
    EXPECT_EQ(f.hand, 0u);
    EXPECT_EQ(f.x, 9.0);
    EXPECT_EQ(f.y, 0.0);
    EXPECT_EQ(f.z, -4.4997253250320455);
    EXPECT_FALSE(f.secondary);
    const u8 nowhere[] = {0x05, 0x00, 0x00, 0x00};  // a vector of nothing is one byte
    Reader rn(nowhere, sizeof nowhere);
    const auto n = sb::Interact::decode(rn);
    EXPECT_TRUE(rn.done());
    EXPECT_EQ(n.x, 0.0);
    Reader cut(interact, sizeof interact - 1);
    sb::Interact::decode(cut);
    EXPECT_FALSE(cut.ok);

    {
        const cb::Animate pkt{300, cb::Animate::kMagicCriticalHit};
        u8 buf[16];
        const usize len = static_cast<usize>(pkt.encode(buf) - buf);
        EXPECT_LE(len, pkt.bound());
        Reader r(buf, len);
        EXPECT_EQ(r.varint(), 300u);
        EXPECT_EQ(r.u8v(), 2u);
        EXPECT_TRUE(r.done());
    }
    {
        const cb::LevelParticles pkt{77, false, true, 1.5, 64.0, -2.25, 0.1f, 0.0f, 0.2f, 0.5f, 0.5f, 0.5f, 3, 1};
        u8 buf[80];
        const usize len = static_cast<usize>(pkt.encode(buf) - buf);
        EXPECT_LE(len, pkt.bound());
        Reader r(buf, len);
        EXPECT_EQ(r.varint(), 77u);
        EXPECT_FALSE(r.boolean());
        EXPECT_TRUE(r.boolean());
        EXPECT_EQ(r.f64(), 1.5);
        EXPECT_EQ(r.f64(), 64.0);
        EXPECT_EQ(r.f64(), -2.25);
        EXPECT_EQ(r.f32(), 0.1f);
        EXPECT_EQ(r.f32(), 0.0f);
        EXPECT_EQ(r.f32(), 0.2f);
        EXPECT_EQ(r.f32(), 0.5f);
        EXPECT_EQ(r.f32(), 0.5f);
        EXPECT_EQ(r.f32(), 0.5f);
        EXPECT_EQ(r.varint(), 3u);
        EXPECT_EQ(r.varint(), 1u);
        EXPECT_TRUE(r.done());
    }
}

// VibrationParticleOption, behind its particle's id: a PositionSource - its type in minecraft:position_source_type, 0 for
// `block`, and a block's place, or 1 for `entity`, its id and how far over its feet - and the ticks it takes.
// ClientboundDebugEventPacket: a subscription's id and its value, of game_events a DebugGameEventInfo: the event's id, and three
// doubles.
TEST(Packets, VibrationParticleAndDebugEventLayouts) {
    const cb::LevelParticles::Vibration way{-3, 70, 12, 300};
    cb::LevelParticles pkt{58, false, false, 0.5, -59.25, 8.5, 0, 0, 0, 0, 0, 0, 1, 0};
    pkt.vibration = &way;
    u8 buf[96];
    usize len = static_cast<usize>(pkt.encode(buf) - buf);
    EXPECT_LE(len, pkt.bound());
    Reader r(buf, len);
    EXPECT_EQ(r.varint(), 58u);
    EXPECT_EQ(r.varint(), 0u);  // PositionSourceType.BLOCK
    EXPECT_EQ(r.be64(), (static_cast<u64>(-3 & 0x3FFFFFF) << 38) | (12ull << 12) | 70ull);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_FALSE(r.boolean());
    EXPECT_FALSE(r.boolean());
    EXPECT_EQ(r.f64(), 0.5);
    EXPECT_EQ(r.f64(), -59.25);
    EXPECT_EQ(r.f64(), 8.5);
    for (int i = 0; i < 6; ++i) EXPECT_EQ(r.f32(), 0.0f);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());

    const cb::LevelParticles::Vibration to_a_warden{-3, 70, 12, 9, 0x7FFFFFFF, 2.4650002f};
    pkt.vibration = &to_a_warden;
    len = static_cast<usize>(pkt.encode(buf) - buf);
    EXPECT_LE(len, pkt.bound());
    Reader e(buf, len);
    EXPECT_EQ(e.varint(), 58u);
    EXPECT_EQ(e.varint(), 1u);  // PositionSourceType.ENTITY
    EXPECT_EQ(e.varint(), 0x7FFFFFFFu);
    EXPECT_EQ(e.f32(), 2.4650002f);
    EXPECT_EQ(e.varint(), 9u);
    EXPECT_FALSE(e.boolean());
    EXPECT_FALSE(e.boolean());
    EXPECT_EQ(e.f64(), 0.5);

    const cb::DebugGameEvent said{15, 200, -1.5, 64.25, 3.0};
    len = static_cast<usize>(said.encode(buf) - buf);
    EXPECT_LE(len, said.bound());
    Reader d(buf, len);
    EXPECT_EQ(d.varint(), 15u);
    EXPECT_EQ(d.varint(), 200u);
    EXPECT_EQ(d.f64(), -1.5);
    EXPECT_EQ(d.f64(), 64.25);
    EXPECT_EQ(d.f64(), 3.0);
    EXPECT_TRUE(d.done());
}

// ItemParticleOption (ItemStackTemplate.STREAM_CODEC: the item's id, the count, a DataComponentPatch - how many
// components are added, how many removed) stands behind its particle's id, before the two booleans
// (ParticleTypes.STREAM_CODEC: the type, then the type's own).
TEST(Packets, ParticlesOfAnItemLayout) {
    cb::LevelParticles pkt{42, false, false, 0.5, -59.3, 8.5, 0.01f, -0.02f, 0.03f, 0.15f, 0.15f, 0.15f, 3, 0};
    pkt.item = 1148;
    u8 buf[96];
    const usize len = static_cast<usize>(pkt.encode(buf) - buf);
    EXPECT_LE(len, pkt.bound());
    Reader r(buf, len);
    EXPECT_EQ(r.varint(), 42u);
    EXPECT_EQ(r.varint(), 1148u);  // the item
    EXPECT_EQ(r.varint(), 1u);     // one of it
    EXPECT_EQ(r.varint(), 0u);     // no component added
    EXPECT_EQ(r.varint(), 0u);     // ...none removed
    EXPECT_FALSE(r.boolean());
    EXPECT_FALSE(r.boolean());
    EXPECT_EQ(r.f64(), 0.5);
    EXPECT_EQ(r.f64(), -59.3);
    EXPECT_EQ(r.f64(), 8.5);
    EXPECT_EQ(r.f32(), 0.01f);
    EXPECT_EQ(r.f32(), -0.02f);
    EXPECT_EQ(r.f32(), 0.03f);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(r.f32(), 0.15f);
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());
}

// BlockParticleOption.streamCodec: "ByteBufCodecs.idMapper(Block.BLOCK_STATE_REGISTRY)" - a VarInt - in the same place. (Of a
// state of 0, air, as of any other: that there is an option is the particle's to say, not the number's.)
TEST(Packets, ParticlesOfABlockLayout) {
    for (const u32 state : {0u, 15u, 30000u}) {
        cb::LevelParticles pkt{1, false, false, 8.5, -58.7, 10.5, 0.125f, 0.49375f, 0.125f, 0.05f, 0.05f, 0.05f, 10, 0};
        pkt.block = state;
        u8 buf[96];
        const usize len = static_cast<usize>(pkt.encode(buf) - buf);
        EXPECT_LE(len, pkt.bound());
        Reader r(buf, len);
        EXPECT_EQ(r.varint(), 1u);
        EXPECT_EQ(r.varint(), state);
        EXPECT_FALSE(r.boolean());
        EXPECT_FALSE(r.boolean());
        EXPECT_EQ(r.f64(), 8.5);
        EXPECT_EQ(r.f64(), -58.7);
        EXPECT_EQ(r.f64(), 10.5);
        EXPECT_EQ(r.f32(), 0.125f);
        EXPECT_EQ(r.f32(), 0.49375f);
        EXPECT_EQ(r.f32(), 0.125f);
        for (int i = 0; i < 3; ++i) EXPECT_EQ(r.f32(), 0.05f);
        EXPECT_EQ(r.varint(), 10u);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_TRUE(r.done());
    }
}

// TrailParticleOption.STREAM_CODEC, in the same place: "Vec3.STREAM_CODEC" - three doubles, where it flies to -,
// "ByteBufCodecs.INT"
// - its colour - and "ByteBufCodecs.VAR_INT": the ticks it takes.
TEST(Packets, ParticlesOfATrailLayout) {
    const cb::LevelParticles::Trail trail{-3.25, -57.5, 1.0e7, 16545810, 300};
    cb::LevelParticles pkt{77, true, true, 0.5, -59.3, 8.5, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1};
    pkt.trail = &trail;
    u8 buf[160];
    const usize len = static_cast<usize>(pkt.encode(buf) - buf);
    EXPECT_LE(len, pkt.bound());
    Reader r(buf, len);
    EXPECT_EQ(r.varint(), 77u);
    EXPECT_EQ(r.f64(), -3.25);
    EXPECT_EQ(r.f64(), -57.5);
    EXPECT_EQ(r.f64(), 1.0e7);
    EXPECT_EQ(r.be32(), 16545810u);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_TRUE(r.boolean());  // overrideLimiter
    EXPECT_TRUE(r.boolean());  // alwaysShow
    EXPECT_EQ(r.f64(), 0.5);
    EXPECT_EQ(r.f64(), -59.3);
    EXPECT_EQ(r.f64(), 8.5);
    for (int i = 0; i < 6; ++i) EXPECT_EQ(r.f32(), 0.0f);
    EXPECT_EQ(r.varint(), 1u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_TRUE(r.done());
}

// SpellParticleOption.streamCodec, in the same place: "ByteBufCodecs.INT" - its colour - and "ByteBufCodecs.FLOAT", its power.
// The speeds are three (xSpeed, ySpeed, zSpeed), and the RandomizationType's id ends it: ALTERNATIVE_WITH_SPEED is 2.
TEST(Packets, ParticlesOfASpellLayout) {
    const cb::LevelParticles::Spell spell{-1, 0.5f};
    cb::LevelParticles pkt{23, false, false, 0.5, -59.3, 8.5, 0.5f, 0.0f, 0.5f, 0.0f, 0.2f, 0.0f, 4, 2};
    pkt.spell = &spell;
    u8 buf[160];
    const usize len = static_cast<usize>(pkt.encode(buf) - buf);
    EXPECT_LE(len, pkt.bound());
    Reader r(buf, len);
    EXPECT_EQ(r.varint(), 23u);
    EXPECT_EQ(r.be32(), 0xFFFFFFFFu);
    EXPECT_EQ(r.f32(), 0.5f);
    EXPECT_FALSE(r.boolean());
    EXPECT_FALSE(r.boolean());
    EXPECT_EQ(r.f64(), 0.5);
    EXPECT_EQ(r.f64(), -59.3);
    EXPECT_EQ(r.f64(), 8.5);
    for (const float f : {0.5f, 0.0f, 0.5f, 0.0f, 0.2f, 0.0f}) EXPECT_EQ(r.f32(), f);
    EXPECT_EQ(r.varint(), 4u);
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_TRUE(r.done());
}

TEST(Packets, ChunkBatchReceivedLayout) {
    const u8 body[] = {0x41, 0x48, 0x00, 0x00};  // 12.5f
    Reader r(body, sizeof body);
    EXPECT_EQ(sb::ChunkBatchReceived::decode(r).desired_chunks_per_tick, 12.5f);
    EXPECT_TRUE(r.done());
    Reader cut(body, 3);
    sb::ChunkBatchReceived::decode(cut);
    EXPECT_FALSE(cut.ok);
}

TEST(Packets, ContainerClickLayout) {
    // ServerboundContainerClickPacket: container id, state id, slot (short), button (byte), input,
    // the changed slots as a map short -> HashedStack, the carried HashedStack. A HashedStack is
    // optional: item, count, a map component type -> hash (int) and a set of removed types.
    u8 buf[128];
    u8* p = put_varint(put_varint(buf, 0), 300);  // container 0, state 300
    p = put_be16(p, static_cast<u16>(-999));
    p = put_u8(p, 0xFF);  // button -1
    p = put_varint(p, sb::ContainerClick::kQuickCraft);
    p = put_varint(p, 2);  // two changed slots
    p = put_be16(p, 36);
    p = put_u8(p, 0);  // 36: empty
    p = put_be16(p, 9);
    p = put_u8(p, 1);                        // 9: a stack
    p = put_varint(put_varint(p, 1084), 1);  //    diamond helmet x 1
    p = put_varint(p, 2);                    //    two hashed components
    p = put_be32(put_varint(p, 3), 0xDEADBEEF);
    p = put_be32(put_varint(p, 13), 0x01020304);
    p = put_varint(put_varint(p, 1), 11);  //    one removed: lore
    p = put_u8(p, 1);                      // carried: stone x 64, no components
    p = put_varint(put_varint(put_varint(put_varint(p, 1), 64), 0), 0);
    Reader r(buf, static_cast<usize>(p - buf));
    sb::ContainerClick c;
    sb::ContainerClick::decode(r, c);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(c.container_id, 0u);
    EXPECT_EQ(c.state_id, 300u);
    EXPECT_EQ(c.slot, -999);
    EXPECT_EQ(c.button, -1);
    EXPECT_EQ(c.input, sb::ContainerClick::kQuickCraft);
    ASSERT_EQ(c.changed_count, 2u);
    EXPECT_EQ(c.changed[0].slot, 36);
    EXPECT_FALSE(c.changed[0].stack.present);
    EXPECT_EQ(c.changed[1].slot, 9);
    EXPECT_TRUE(c.changed[1].stack.present);
    EXPECT_EQ(c.changed[1].stack.item, 1084u);
    EXPECT_EQ(c.changed[1].stack.count, 1);
    EXPECT_EQ(c.changed[1].stack.components, 3u);
    EXPECT_EQ(c.changed[1].stack.highest_type, 13u);
    EXPECT_TRUE(c.carried.present);
    EXPECT_EQ(c.carried.item, 1u);
    EXPECT_EQ(c.carried.count, 64);
    EXPECT_EQ(c.carried.components, 0u);

    // An input outside the enum is PICKUP (ByIdMap ... ZERO); more than 128 changed slots is an error.
    const u8 odd[] = {0, 1, 0, 5, 0, 99, 0, 0};
    Reader ro(odd, sizeof odd);
    sb::ContainerClick::decode(ro, c);
    EXPECT_TRUE(ro.done());
    EXPECT_EQ(c.input, sb::ContainerClick::kPickup);
    EXPECT_EQ(c.slot, 5);
    const u8 many[] = {0, 1, 0, 5, 0, 0, 0x81, 0x01};
    Reader rm(many, sizeof many);
    sb::ContainerClick::decode(rm, c);
    EXPECT_FALSE(rm.ok);
    const u8 hashes[] = {1, 1, 1, 0x81, 0x02};  // 257 hashed components
    Reader rh(hashes, sizeof hashes);
    sb::HashedStack::decode(rh);
    EXPECT_FALSE(rh.ok);

    const u8 pick[] = {0, 0, 0, 0, 0, 0, 0x10, 0x05, 1};
    Reader rp(pick, sizeof pick);
    const auto pk = sb::PickItemFromBlock::decode(rp);
    EXPECT_TRUE(rp.done());
    EXPECT_EQ(pk.pos, (BlockPos{0, 5, 1}));
    EXPECT_TRUE(pk.include_data);
}

// What an operator is told of a mob's mind, and what it asks with (read from the 26.3 jar:
// ServerboundDebugSubscriptionRequestPacket, ClientboundDebugEntityValuePacket, DebugSubscription.Update,
// DebugGoalInfo, DebugPathInfo, Path.DEBUG_STREAM_CODEC, Node.DEBUG_STREAM_CODEC).
TEST(Packets, DebugSubscriptionLayouts) {
    // The request: a count and the ids of minecraft:debug_subscription - here goal_selectors (4) and entity_paths (5).
    const u8 request[] = {0x02, 0x04, 0x05};
    Reader rq(request, sizeof request);
    const auto asked = sb::DebugSubscriptionRequest::decode(rq, 16);
    EXPECT_TRUE(rq.done());
    EXPECT_TRUE(asked.ok);
    EXPECT_EQ(asked.subscriptions, 0x30u);
    const u8 unknown[] = {0x01, 0x10};  // an id the registry has not: the codec throws
    Reader ru(unknown, sizeof unknown);
    EXPECT_FALSE(sb::DebugSubscriptionRequest::decode(ru, 16).ok);
    const u8 many[] = {0x21};  // more than the 32 a set may hold
    Reader rm(many, sizeof many);
    EXPECT_FALSE(sb::DebugSubscriptionRequest::decode(rm, 16).ok);

    // goal_selectors: the list of DebugGoal - priority, running, the class's simple name.
    const cb::DebugGoal goals[] = {{0, false, "FloatGoal"}, {3, true, "TemptGoal"}, {300, false, "X"}};
    u8 value[256];
    const usize value_len = static_cast<usize>(cb::put_debug_goals(value, goals) - value);
    EXPECT_LE(value_len, cb::debug_goals_bound(goals));
    const cb::DebugEntityValue told{1000, 4, true, {value, value_len}};
    u8 buf[512];
    const usize n = static_cast<usize>(told.encode(buf) - buf);
    EXPECT_LE(n, told.bound());
    Reader r(buf, n);
    EXPECT_EQ(r.varint(), 1000u);  // the entity
    EXPECT_EQ(r.varint(), 4u);     // the subscription: the codec dispatches on it
    EXPECT_EQ(r.u8v(), 1);         // Optional: a value follows
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_EQ(r.varint(), 0u);
    EXPECT_EQ(r.u8v(), 0);
    EXPECT_EQ(r.str(255), "FloatGoal");
    EXPECT_EQ(r.varint(), 3u);
    EXPECT_EQ(r.u8v(), 1);
    EXPECT_EQ(r.str(255), "TemptGoal");
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.u8v(), 0);
    EXPECT_EQ(r.str(255), "X");
    EXPECT_TRUE(r.done());

    // No value any more: the Optional is empty, and nothing follows it.
    const cb::DebugEntityValue gone{7, 5, false, {}};
    const usize gone_len = static_cast<usize>(gone.encode(buf) - buf);
    EXPECT_EQ(gone_len, 3u);
    EXPECT_EQ(buf[0], 7);
    EXPECT_EQ(buf[1], 5);
    EXPECT_EQ(buf[2], 0);

    // entity_paths: reached, nextNodeIndex as an int, the target as a block position, then four lists of nodes -
    // the path, the open set, the closed set, the targets -, the distance at which a node counts as passed, and in how many ticks
    // it is asked whether it has got anywhere (stuckCountdown).
    const cb::DebugNode nodes[] = {{1, -60, 2, 0.0f, 0.0f, true, 2, 9.5f}, {2, -60, 2, 1.0f, 8.0f, false, 9, 12.25f}};
    const cb::DebugNode target[] = {{7, -60, -3, 0.0f, 0.0f, false, 0, 0.0f}};
    const cb::DebugPath path{true, 1, 7, -60, -3, nodes, {nodes + 1, 1}, {nodes, 1}, target, 0.45f, 100};
    const usize path_len = static_cast<usize>(path.encode(buf) - buf);
    EXPECT_LE(path_len, path.bound());
    Reader rp(buf, path_len);
    EXPECT_EQ(rp.u8v(), 1);
    EXPECT_EQ(rp.be32(), 1u);
    EXPECT_EQ(proto::unpack_block_pos(rp.be64()), (BlockPos{7, -60, -3}));
    const auto node = [&](const cb::DebugNode& want) {
        EXPECT_EQ(static_cast<i32>(rp.be32()), want.x);
        EXPECT_EQ(static_cast<i32>(rp.be32()), want.y);
        EXPECT_EQ(static_cast<i32>(rp.be32()), want.z);
        EXPECT_EQ(rp.f32(), want.walked);
        EXPECT_EQ(rp.f32(), want.malus);
        EXPECT_EQ(rp.u8v() != 0, want.closed);
        EXPECT_EQ(rp.varint(), want.type);
        EXPECT_EQ(rp.f32(), want.f);
    };
    EXPECT_EQ(rp.varint(), 2u);
    node(nodes[0]);
    node(nodes[1]);
    EXPECT_EQ(rp.varint(), 1u);
    node(nodes[1]);
    EXPECT_EQ(rp.varint(), 1u);
    node(nodes[0]);
    EXPECT_EQ(rp.varint(), 1u);
    node(target[0]);
    EXPECT_EQ(rp.f32(), 0.45f);
    EXPECT_EQ(rp.varint(), 100u);
    EXPECT_TRUE(rp.done());

    // brains: DebugBrainDump.STREAM_CODEC - two strings, an int, two floats, a string, a boolean, an int, four lists
    // of strings and two sets of block positions.
    const std::string activities[] = {"core", "idle"}, behaviors[] = {"Swim", "RunOne: [DoNothing]"};
    const std::string memories[] = {"look_target: -", "walk_target: BlockPos{x=1, y=-60, z=2}"};
    const cb::DebugBrain brain{"SlimFox", 12.0f, 40.0f, activities, behaviors, memories};
    const usize brain_len = static_cast<usize>(brain.encode(buf) - buf);
    EXPECT_LE(brain_len, brain.bound());
    Reader rb(buf, brain_len);
    EXPECT_EQ(rb.str(255), "SlimFox");           // name
    EXPECT_EQ(rb.str(255), "");                  // profession
    EXPECT_EQ(rb.be32(), 0u);                    // xp
    EXPECT_EQ(rb.f32(), 12.0f);                  // health
    EXPECT_EQ(rb.f32(), 40.0f);                  // maxHealth
    EXPECT_EQ(rb.str(255), "");                  // inventory
    EXPECT_EQ(rb.u8v(), 0);                      // wantsGolem
    EXPECT_EQ(static_cast<i32>(rb.be32()), -1);  // angerLevel
    EXPECT_EQ(rb.varint(), 2u);                  // activities
    EXPECT_EQ(rb.str(255), "core");
    EXPECT_EQ(rb.str(255), "idle");
    EXPECT_EQ(rb.varint(), 2u);  // behaviors
    EXPECT_EQ(rb.str(255), "Swim");
    EXPECT_EQ(rb.str(255), "RunOne: [DoNothing]");
    EXPECT_EQ(rb.varint(), 2u);  // memories
    EXPECT_EQ(rb.str(255), "look_target: -");
    EXPECT_EQ(rb.str(255), "walk_target: BlockPos{x=1, y=-60, z=2}");
    EXPECT_EQ(rb.varint(), 0u);  // gossips
    EXPECT_EQ(rb.varint(), 0u);  // pois
    EXPECT_EQ(rb.varint(), 0u);  // potentialPois
    EXPECT_TRUE(rb.done());

    // ...and of a villager, which has all of it.
    const std::string gossips[] = {"SlimFox: MINOR_NEGATIVE: 25"};
    const BlockPos places[] = {{1, 64, 2}, {-3, 70, 4}}, maybe[] = {{5, 6, 7}};
    cb::DebugBrain villager = brain;
    villager.profession = "minecraft:farmer", villager.xp = 12, villager.wants_golem = true;
    villager.gossips = gossips, villager.places = places, villager.potential_places = maybe;
    std::vector<u8> large(villager.bound());
    const usize villager_len = static_cast<usize>(villager.encode(large.data()) - large.data());
    ASSERT_LE(villager_len, large.size());
    Reader rv(large.data(), villager_len);
    EXPECT_EQ(rv.str(255), "SlimFox");
    EXPECT_EQ(rv.str(255), "minecraft:farmer");  // profession
    EXPECT_EQ(rv.be32(), 12u);                   // xp
    rv.f32(), rv.f32();
    EXPECT_EQ(rv.str(255), "");
    EXPECT_EQ(rv.u8v(), 1);  // wantsGolem
    rv.be32();
    for (u32 lists = 0; lists < 3; ++lists)
        for (u32 left = rv.varint(); left > 0; --left) rv.str(255);
    EXPECT_EQ(rv.varint(), 1u);  // gossips
    EXPECT_EQ(rv.str(255), "SlimFox: MINOR_NEGATIVE: 25");
    EXPECT_EQ(rv.varint(), 2u);  // pois
    EXPECT_EQ(rv.be64(), pack_block_pos(1, 64, 2));
    EXPECT_EQ(rv.be64(), pack_block_pos(-3, 70, 4));
    EXPECT_EQ(rv.varint(), 1u);  // potentialPois
    EXPECT_EQ(rv.be64(), pack_block_pos(5, 6, 7));
    EXPECT_TRUE(rv.done());
}

namespace {

// The body of a packet at its widest: every VarInt in five bytes, which vanilla's reader takes for any number, and every
// character in three.
struct Widest {
    std::vector<u8> b;
    Widest& var(u32 v) {
        for (u32 i = 0; i < 5; ++i) b.push_back(static_cast<u8>((v >> (7 * i) & 0x7F) | (i < 4 ? 0x80 : 0)));
        return *this;
    }
    Widest& raw(usize n, u8 v = 1) {
        b.insert(b.end(), n, v);
        return *this;
    }
    Widest& text(u32 chars) {
        var(3 * chars);
        for (u32 i = 0; i < chars; ++i) b.insert(b.end(), {0xE4, 0xB8, 0x96});  // U+4E16
        return *this;
    }
    Widest& name(u32 chars) { return var(chars).raw(chars, 'a'); }  // an identifier, which is ASCII
    Widest& brand() {
        static constexpr std::string_view kBrand = "minecraft:brand";
        var(static_cast<u32>(kBrand.size()));
        b.insert(b.end(), kBrand.begin(), kBrand.end());
        return *this;
    }
    Widest& hashed_stack() {
        raw(1).var(1).var(64).var(256);
        for (u32 i = 0; i < 256; ++i) var(i).raw(4);
        var(256);
        for (u32 i = 0; i < 256; ++i) var(i);
        return *this;
    }
};

}  // namespace

// proto/body_limits.hpp: a number that is too small there puts players out. What can be sent at the most is taken by the packet's
// reader to its end - and with a byte more, which is what a reactor hands on of anything longer, is not.
TEST(Packets, TheWidestOfEachIsWithinItsLimit) {
    namespace id = ids::play::sb;
    const auto check = [](u32 which, Widest w, auto&& decode, bool exact = true) {
        const u32 most = kPlayBodyLimits[which].bytes;
        EXPECT_TRUE(kPlayBodyLimits[which].read) << id::kNames[which];
        EXPECT_LE(w.b.size(), most) << id::kNames[which];
        EXPECT_EQ(w.b.size() == most, exact) << id::kNames[which] << ": " << w.b.size();
        Reader r(w.b.data(), w.b.size());
        decode(r);
        EXPECT_TRUE(r.done()) << id::kNames[which];
        w.raw(1);
        Reader longer(w.b.data(), w.b.size());
        decode(longer);
        EXPECT_FALSE(longer.done()) << id::kNames[which];
    };
    check(id::kAcceptTeleportation, Widest().var(7).raw(32), sb::AcceptTeleportation::decode);
    check(id::kAttack, Widest().var(7), sb::Attack::decode);
    check(id::kBundleItemSelected, Widest().var(7).var(1), sb::BundleItemSelected::decode);
    check(id::kChangeGameMode, Widest().var(1), sb::ChangeGameMode::decode);
    check(id::kChatAck, Widest().var(1), sb::ChatAck::decode);
    check(id::kChatCommand, Widest().text(32767), sb::ChatCommand::decode);
    Widest command;
    command.text(32767).raw(16).var(8);
    for (u32 i = 0; i < 8; ++i) command.text(16).raw(256);
    check(id::kChatCommandSigned, command.var(0).raw(4), sb::ChatCommand::decode_signed);
    check(id::kChat, Widest().text(256).raw(16).raw(1 + 256).var(0).raw(4), sb::Chat::decode);
    check(id::kChatSessionUpdate, Widest().raw(24).var(512).raw(512).var(4096).raw(4096), sb::ChatSessionUpdate::decode);
    check(id::kChunkBatchReceived, Widest().raw(4), sb::ChunkBatchReceived::decode);
    check(id::kClientCommand, Widest().var(2), sb::ClientCommand::decode);
    Widest rules;
    rules.var(256);
    for (u32 i = 0; i < 256; ++i) rules.var(i % 50).text(64);
    check(id::kSetGameRule, rules, [](Reader& r) { sb::SetGameRule::decode(r, 50); });
    check(id::kClientInformation, Widest().text(16).raw(1).var(0).raw(2).var(1).raw(2).var(2), sb::ClientInformation::decode);
    check(id::kCommandSuggestion, Widest().var(1).text(32500), sb::CommandSuggestion::decode);
    check(id::kContainerButtonClick, Widest().var(1).var(1), sb::ContainerButtonClick::decode);
    Widest click;
    click.var(0).var(1).raw(3).var(0).var(128);
    for (u32 i = 0; i < 128; ++i) click.raw(2).hashed_stack();
    check(id::kContainerClick, click.hashed_stack(), [](Reader& r) {
        sb::ContainerClick c;
        sb::ContainerClick::decode(r, c);
    });
    check(id::kContainerClose, Widest().var(1), sb::ContainerClose::decode);
    check(id::kContainerSlotStateChanged, Widest().var(1).var(1).raw(1), sb::ContainerSlotStateChanged::decode);
    check(id::kCustomClickAction, Widest().name(32767).var(65536).raw(65536), sb::CustomClickAction::decode, false);
    Widest debug;
    debug.var(32);
    for (u32 i = 0; i < 32; ++i) debug.var(i);
    check(id::kDebugSubscriptionRequest, debug, [](Reader& r) { r.ok &= sb::DebugSubscriptionRequest::decode(r, 32).ok; });
    // (A brand; the list of mods, which is as long as a frame holds, and a channel nobody knows: ClientSays.)
    const auto says = [](Reader& r) {
        if (server::ClientSays().take(r) != server::ClientSays::Took::kFine) r.ok = false;
    };
    check(id::kCustomPayload, Widest().brand().text(32767), says, false);
    Widest book;
    book.var(40).var(100);
    for (u32 i = 0; i < 100; ++i) book.text(1024);
    check(id::kEditBook, book.raw(1).text(32), sb::EditBook::decode);
    check(id::kInteract, Widest().var(1).var(1).raw(6, 0x05).var(1).raw(1), sb::Interact::decode);  // (bit 2: a long scale)
    check(id::kJigsawGenerate, Widest().raw(8).var(20).raw(1), sb::JigsawGenerate::decode);
    check(id::kKeepAlive, Widest().raw(8), [](Reader& r) { r.be64(); });
    check(id::kMovePlayerPos, Widest().raw(25), sb::MovePlayer::decode_pos);
    check(id::kMovePlayerPosRot, Widest().raw(33), sb::MovePlayer::decode_pos_rot);
    check(id::kMovePlayerRot, Widest().raw(9), sb::MovePlayer::decode_rot);
    check(id::kMovePlayerStatusOnly, Widest().raw(1), sb::MovePlayer::decode_status);
    check(id::kMoveVehicle, Widest().raw(33), sb::MoveVehicle::decode);
    check(id::kPaddleBoat, Widest().raw(2), sb::PaddleBoat::decode);
    check(id::kPickItemFromBlock, Widest().raw(9), sb::PickItemFromBlock::decode);
    check(id::kPickItemFromEntity, Widest().var(1).raw(1), sb::PickItemFromEntity::decode);
    check(id::kPingRequest, Widest().raw(8), [](Reader& r) { r.be64(); });
    check(id::kPlaceRecipe, Widest().var(1).var(1).raw(1), sb::PlaceRecipe::decode);
    check(id::kPlayerAbilities, Widest().raw(1), sb::PlayerAbilities::decode);
    check(id::kPlayerAction, Widest().var(8).raw(9).var(1), sb::PlayerAction::decode);
    check(id::kPlayerCommand, Widest().var(1).var(6).var(1), sb::PlayerCommand::decode);
    check(id::kPlayerInput, Widest().raw(1), sb::PlayerInput::decode);
    check(id::kPunch, Widest(), sb::Punch::decode);
    check(id::kRecipeBookChangeSettings, Widest().var(3).raw(2), sb::RecipeBookChangeSettings::decode);
    check(id::kRecipeBookSeenRecipe, Widest().var(1), sb::RecipeBookSeenRecipe::decode);
    check(id::kRenameItem, Widest().text(32767), sb::RenameItem::decode);
    // (Its tab is an identifier, and so a third of what a text of as many characters may be.)
    check(id::kSeenAdvancements, Widest().var(0).name(32767), sb::SeenAdvancements::decode, false);
    check(id::kSetBeacon, Widest().raw(1).var(1).raw(1).var(1), sb::SetBeacon::decode);
    check(id::kSetCarriedItem, Widest().raw(2), sb::SetCarriedItem::decode);
    check(id::kSetCommandBlock, Widest().raw(8).text(32767).var(2).raw(1), sb::SetCommandBlock::decode);
    check(id::kSetCommandMinecart, Widest().var(1).text(32767).raw(1), sb::SetCommandMinecart::decode);
    check(id::kSetJigsawBlock, Widest().raw(8).name(32767).name(32767).name(32767).text(32767).text(32767).var(1).var(1),
          sb::SetJigsawBlock::decode, false);
    check(id::kSetStructureBlock,
          Widest().raw(8).var(3).var(3).text(32767).raw(6).var(2).var(3).text(128).raw(4).raw(9, 0x81).raw(1).raw(1),
          sb::SetStructureBlock::decode);
    check(id::kSetTestBlock, Widest().raw(8).var(3).text(32767), sb::SetTestBlock::decode);
    check(id::kSignUpdate, Widest().raw(8).text(384).text(384).text(384).text(384).var(1), sb::SignUpdate::decode);
    check(id::kSpectatorAction, Widest().var(1), sb::SpectatorAction::decode);
    check(id::kTeleportToEntity, Widest().raw(16), sb::TeleportToEntity::decode);
    check(id::kUseItemOn, Widest().var(1).raw(8).var(5).raw(12).raw(2).var(1), sb::UseItemOn::decode);
    check(id::kUseItem, Widest().var(1).var(1).raw(8), sb::UseItem::decode);

    // An action that is none (readEnum) - and what the client is told of it, and of an id there is not.
    const u8 none[] = {3};
    Reader r(none, 1);
    sb::ClientCommand::decode(r);
    EXPECT_FALSE(r.done());
    EXPECT_EQ(undecodable(id::kNames, id::kClientCommand),
              "Internal Exception: io.netty.handler.codec.DecoderException: Failed to decode packet "
              "'serverbound/minecraft:client_command'");
    EXPECT_EQ(
        undecodable(id::kNames, id::kCount),
        "Internal Exception: io.netty.handler.codec.DecoderException: Received unknown packet id " + std::to_string(id::kCount));
}

// ClientDebugInfo.quota: 8388608 characters of all the properties a client names, each with its mod's name and its own - over all
// of its lists, and what is said twice in one list counts once.
TEST(ClientSays, ItsPropertiesHaveSoManyCharactersAndNoMore) {
    using server::ClientSays;
    using Took = ClientSays::Took;
    // A list of as many mods, "a:<n>" with thirty-two properties of a hundred and twenty-eight characters.
    const auto list = [](u32 first, u32 mods, u32 twice = 1) {
        std::vector<u8> b = {18};
        const auto text = [&](std::string_view s) {
            b.insert(b.end(), {static_cast<u8>((s.size() & 0x7F) | 0x80), static_cast<u8>(s.size() >> 7)});
            b.insert(b.end(), s.begin(), s.end());
        };
        constexpr std::string_view kChannel = "minecraft:mod_list";
        b.insert(b.end(), kChannel.begin(), kChannel.end());
        const u32 count = mods * twice;
        b.insert(b.end(), {static_cast<u8>((count & 0x7F) | 0x80), static_cast<u8>(count >> 7)});
        for (u32 i = 0; i < count; ++i) {
            text("a:" + std::to_string(10000 + first + i % mods));
            b.push_back(32);
            for (u32 k = 0; k < 32; ++k) text("b:" + std::to_string(10 + k)), text(std::string(128, 'v'));
        }
        return b;
    };
    // Of each property: 1 + 5 of its mod, 1 + 2 of its own, 128.
    constexpr u32 kOfAMod = 32 * 137, kFit = ClientSays::kQuota / kOfAMod;
    static_assert(ClientSays::kQuota == 8388608 && kFit == 1913 && kFit < ClientSays::kMostMods);
    const auto take = [](ClientSays& who, const std::vector<u8>& b) {
        Reader r(b.data(), b.size());
        return who.take(r);
    };
    ClientSays who;
    EXPECT_EQ(take(who, list(0, 10, 2)), Took::kFine);
    EXPECT_EQ(who.quota, ClientSays::kQuota - 10 * kOfAMod);
    EXPECT_EQ(take(who, list(10, kFit - 10)), Took::kFine);
    EXPECT_EQ(who.quota, ClientSays::kQuota - kFit * kOfAMod);
    EXPECT_EQ(take(who, list(kFit, 1)), Took::kFails);  // "Max property storage quota reached"
}

// ServerboundCustomPayloadPacket.STREAM_CODEC, and what ServerCommonPacketListenerImpl.handleCustomPayload does with it: a brand
// and a list of mods, each said once.
TEST(ClientSays, ABrandIsSaidOnceAndAModsPropertyToo) {
    using server::ClientSays;
    using Took = ClientSays::Took;
    std::vector<u8> b;
    const auto begin = [&](std::string_view channel) {
        b.assign(1, static_cast<u8>(channel.size())), b.insert(b.end(), channel.begin(), channel.end());
    };
    const auto text = [&](std::string_view s) { b.push_back(static_cast<u8>(s.size())), b.insert(b.end(), s.begin(), s.end()); };
    const auto take = [&](ClientSays& who) {
        Reader r(b.data(), b.size());
        return who.take(r);
    };
    ClientSays who;
    begin("minecraft:brand"), text("vanilla");
    EXPECT_EQ(take(who), Took::kFine);
    EXPECT_TRUE(who.branded);
    EXPECT_EQ(take(who), Took::kFails);  // "Brand already set to vanilla"
    begin("brand"), text("vanilla"), b.push_back(0);
    EXPECT_EQ(take(who), Took::kUnreadable);  // (a byte behind it)
    begin("minecraft:brand");
    EXPECT_EQ(take(who), Took::kUnreadable);

    // What Mojang's client says: ModListPayload.createClient(), none - as often as it likes.
    begin("minecraft:mod_list"), b.push_back(0);
    EXPECT_EQ(take(who), Took::kFine);
    EXPECT_EQ(take(who), Took::kFine);
    EXPECT_EQ(who.properties, 0u);
    // Two mods: one with two properties, one with none.
    begin("minecraft:mod_list"), b.push_back(2);
    text("x:lamp"), b.push_back(2), text("x:version"), text("1.0"), text("name"), text("Lamp");
    text("x:rug"), b.push_back(0);
    EXPECT_EQ(take(who), Took::kFine);
    EXPECT_EQ(who.properties, 2u);
    EXPECT_EQ(take(who), Took::kFails);  // "Duplicate mod property: x:lamp/minecraft:name, ..."
    // The same property of another mod is another; and of a mod that one list names twice the last is what counts (a HashMap).
    begin("minecraft:mod_list"), b.push_back(2);
    text("x:rug"), b.push_back(1), text("name"), text("Rug");
    text("x:rug"), b.push_back(1), text("x:version"), text("2");
    EXPECT_EQ(take(who), Took::kFine);
    EXPECT_EQ(who.properties, 3u);
    begin("minecraft:mod_list"), b.push_back(1), text("x:rug"), b.push_back(1), text("name"), text("Rug");
    EXPECT_EQ(take(who), Took::kFine);
    // Cut short; a mod whose name is none; thirty-three properties; 8193 mods; a value of 129 characters.
    b.pop_back();
    EXPECT_EQ(take(who), Took::kUnreadable);
    begin("minecraft:mod_list"), b.push_back(1), text("X:rug"), b.push_back(0);
    EXPECT_EQ(take(who), Took::kUnreadable);
    begin("minecraft:mod_list"), b.push_back(1), text("x:hat"), b.push_back(33);
    for (u32 i = 0; i < 33; ++i) text("x:p" + std::to_string(i)), text("");
    EXPECT_EQ(take(who), Took::kUnreadable);
    begin("minecraft:mod_list"), b.insert(b.end(), {0x81, 0x40});
    EXPECT_EQ(take(who), Took::kUnreadable);
    begin("minecraft:mod_list"), b.push_back(1), text("x:hat"), b.push_back(1), text("x:p"), b.insert(b.end(), {0x81, 0x01});
    b.insert(b.end(), 129, 'v');
    EXPECT_EQ(take(who), Took::kUnreadable);
    // A mod's name of 256 characters, its property's of 64 and a value of 128 characters, of three bytes each: and of none one
    // more.
    const auto wide = [&](u32 mod, u32 property, u32 value) {
        const auto put = [&](const std::string& s) {
            b.insert(b.end(), {static_cast<u8>((s.size() & 0x7F) | 0x80), static_cast<u8>(s.size() >> 7)});
            b.insert(b.end(), s.begin(), s.end());
        };
        std::string of_threes;
        for (u32 i = 0; i < value; ++i) of_threes += "\u4e16";
        begin("minecraft:mod_list"), b.push_back(1), put("x:" + std::string(mod - 2, 'm')), b.push_back(1);
        put("x:" + std::string(property - 2, 'p')), put(of_threes);
        return take(who);
    };
    const u32 before_wide = who.quota;
    EXPECT_EQ(wide(256, 64, 128), Took::kFine);
    EXPECT_EQ(who.quota, before_wide - (255 + 63 + 128));  // (what stands between a namespace and a path costs nothing)
    EXPECT_EQ(wide(257, 64, 128), Took::kUnreadable);
    EXPECT_EQ(wide(256, 65, 128), Took::kUnreadable);
    EXPECT_EQ(wide(256, 64, 129), Took::kUnreadable);
    // A channel nobody knows: 32767 bytes, whatever they are, and no more.
    begin("minecraft:register"), b.insert(b.end(), 32767, 0xFF);
    EXPECT_EQ(take(who), Took::kFine);
    b.push_back(0);
    EXPECT_EQ(take(who), Took::kUnreadable);
    begin("Not a name");
    EXPECT_EQ(take(who), Took::kUnreadable);
}
