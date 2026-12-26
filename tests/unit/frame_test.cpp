// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <cstring>
#include <random>
#include <string>

#include "proto/frame.hpp"
#include "proto/wire.hpp"

using namespace proto;

namespace {
struct Blob {
    static constexpr u32 kId = 0x85;  // two-byte id on purpose
    std::string data;
    usize bound() const { return data.size(); }
    u8* encode(u8* p) const { return put_bytes(p, data.data(), data.size()); }
};

std::string body_of(const Blob& b) {
    std::string s = "\x85\x01";
    return s + b.data;
}
}  // namespace

TEST(Frame, UncompressedRoundTrip) {
    base::ByteBuf out;
    const Blob a{"hello"}, b{std::string(5000, 'x')};
    write_packet(out, kNoCompression, a);
    write_packet(out, kNoCompression, b);

    const u8* p = out.data;
    const u8* end = out.data + out.len;
    std::span<const u8> body;
    u32 used = 0;
    ASSERT_EQ(frame_split(p, end, kMaxFrame, body, used), FrameStatus::Ok);
    EXPECT_EQ(std::string(body.begin(), body.end()), body_of(a));
    p += used;
    ASSERT_EQ(frame_split(p, end, kMaxFrame, body, used), FrameStatus::Ok);
    EXPECT_EQ(std::string(body.begin(), body.end()), body_of(b));
    p += used;
    EXPECT_EQ(p, end);
}

TEST(Frame, CompressedRoundTrip) {
    std::mt19937 rng(7);
    base::ByteBuf out;
    std::vector<Blob> blobs;
    blobs.push_back({"tiny"});                    // below threshold: stored
    blobs.push_back({std::string(253, 'a')});     // body = 255 bytes: still stored
    blobs.push_back({std::string(254, 'a')});     // body = 256 bytes: compressed
    blobs.push_back({std::string(100000, 'z')});  // very compressible
    std::string noise(70000, 0);
    for (auto& ch : noise) ch = static_cast<char>(rng());
    blobs.push_back({noise});  // incompressible: grows a little
    for (const auto& b : blobs) write_packet(out, 256, b);

    const u8* p = out.data;
    const u8* end = out.data + out.len;
    for (usize i = 0; i < blobs.size(); ++i) {
        std::span<const u8> frame, body;
        u32 used = 0;
        ASSERT_EQ(frame_split(p, end, kMaxFrame, frame, used), FrameStatus::Ok) << i;
        const bool stored = frame[0] == 0;
        EXPECT_EQ(stored, body_of(blobs[i]).size() < 256) << i;
        EXPECT_EQ(body_size(frame, 256), body_of(blobs[i]).size()) << i;  // known before it is inflated
        ASSERT_TRUE(frame_inflate(frame, 256, body)) << i;
        EXPECT_EQ(std::string(body.begin(), body.end()), body_of(blobs[i])) << i;
        p += used;
    }
    EXPECT_EQ(p, end);
}

namespace {
// The body of the one frame in `out`. (A client is not held to what a server takes from one, kMaxInflated.)
std::string only_body(const base::ByteBuf& out, i32 threshold) {
    std::span<const u8> frame, body;
    u32 used = 0;
    EXPECT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, frame, used), FrameStatus::Ok);
    EXPECT_EQ(used, out.len);
    if (threshold >= 0)
        EXPECT_TRUE(frame_inflate(frame, threshold, body, kMaxBody));
    else
        body = frame;
    return {body.begin(), body.end()};
}
std::string noise(usize n) {
    std::mt19937 rng(static_cast<u32>(n));
    std::string s(n, 0);
    for (auto& ch : s) ch = static_cast<char>(rng());
    return s;
}
}  // namespace

// Three bytes of length are what a frame may have as it travels (Varint21LengthFieldPrepender stands behind
// CompressionEncoder), 8 MiB what a body may have before it is deflated (CompressionEncoder, MAXIMUM_UNCOMPRESSED_LENGTH).
TEST(Frame, ABodyOfMoreThanAFrameGoesIfItDeflatesToOne) {
    base::ByteBuf out;
    for (const usize n : {usize{kMaxFrame} - 2, usize{3} << 20, usize{kMaxBody} - 2}) {
        const Blob b{std::string(n, 'z')};
        out.clear();
        ASSERT_TRUE(try_write_packet(out, 256, b)) << n;
        EXPECT_LT(out.len, 100000u) << n;
        EXPECT_TRUE(only_body(out, 256) == body_of(b)) << n;
    }
    // What fits no frame leaves nothing behind, and what was written before it is whole.
    out.clear();
    write_packet(out, 256, Blob{"before"});
    const u32 len = out.len;
    EXPECT_FALSE(try_write_packet(out, 256, Blob{std::string(kMaxBody - 1, 'z')}));  // a byte more than vanilla's encoder takes
    EXPECT_EQ(out.len, len);
    EXPECT_FALSE(try_write_packet(out, 256, Blob{noise(kMaxFrame + 10)}));  // it does not deflate
    EXPECT_EQ(out.len, len);
    EXPECT_FALSE(try_write_packet(out, kNoCompression, Blob{std::string(3u << 20, 'z')}));  // nothing is deflated here
    EXPECT_EQ(out.len, len);
    EXPECT_EQ(only_body(out, 256), body_of(Blob{"before"}));
}

// ...and one of less always goes: noise, which deflating only makes longer, as it is.
TEST(Frame, ABodyOfLessThanAFrameAlwaysFitsOne) {
    base::ByteBuf out;
    for (const i32 threshold : {kNoCompression, 256}) {
        for (const usize less : {3u, 40u, 400u, 4000u}) {
            const Blob b{noise(kMaxFrame - less)};  // (its id is two bytes more)
            out.clear();
            ASSERT_TRUE(try_write_packet(out, threshold, b)) << less;
            EXPECT_TRUE(only_body(out, threshold) == body_of(b)) << less;
        }
    }
}

TEST(Frame, AStoredFrameThatDoesNotFitIsNotWritten) {
    base::ByteBuf out;
    const std::vector<u8> tail(kMaxFrame - 1 - 2 * kVarIntMaxBytes, 'q'), more(tail.size() + 1, 'q');
    ASSERT_TRUE(fits_stored(tail.size()));
    frame_stored(out, 256, 0x41, 7, tail);
    const std::string body = only_body(out, 256);
    ASSERT_EQ(body.size(), tail.size() + 2);
    EXPECT_EQ(body.substr(0, 3), "\x41\x07q");
    const u32 len = out.len;
    EXPECT_FALSE(fits_stored(more.size()));
    frame_stored(out, 256, 0x41, 8, more);
    EXPECT_EQ(out.len, len);
    // ...of its three runs together, which stand one behind the other.
    const std::vector<u8> one{'q'}, two{'r', 's'};
    frame_stored(out, 256, 0x41, 8, one, tail, one);
    EXPECT_EQ(out.len, len);
    out.clear();
    frame_stored(out, 256, 0x41, 8, two, one, two);
    EXPECT_EQ(only_body(out, 256), "\x41\x08rsqrs");
}

TEST(Frame, SplitNeedsMoreOnEveryPrefix) {
    base::ByteBuf out;
    write_packet(out, kNoCompression, Blob{std::string(300, 'q')});
    std::span<const u8> body;
    u32 used = 0;
    for (u32 n = 0; n < out.len; ++n)
        EXPECT_EQ(frame_split(out.data, out.data + n, kMaxFrame, body, used), FrameStatus::NeedMore) << n;
    EXPECT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, body, used), FrameStatus::Ok);
    EXPECT_EQ(used, out.len);
}

TEST(Frame, SplitRejectsBadLengths) {
    std::span<const u8> body;
    u32 used = 0;
    const u8 zero[16] = {0};
    EXPECT_EQ(frame_split(zero, zero + 16, kMaxFrame, body, used), FrameStatus::Bad);
    const u8 long_len[16] = {0x80, 0x80, 0x80, 0x01};  // 4-byte length
    EXPECT_EQ(frame_split(long_len, long_len + 16, kMaxFrame, body, used), FrameStatus::Bad);
    EXPECT_EQ(frame_split(long_len, long_len + 3, kMaxFrame, body, used), FrameStatus::Bad);
    const u8 big[16] = {0xFF, 0x7F};  // 16383 > limit 1024
    EXPECT_EQ(frame_split(big, big + 16, 1024, body, used), FrameStatus::Bad);
}

TEST(Frame, BodySizeOfOddFrames) {
    const u8 raw[] = {0x80, 0x00, 1, 2};  // without compression all of it is the body; with it, a nought in two bytes: stored
    EXPECT_EQ(body_size(raw, kNoCompression), 4u);
    EXPECT_EQ(body_size(raw, 256), 2u);
    std::span<const u8> body;
    ASSERT_TRUE(frame_inflate(raw, 256, body));
    EXPECT_EQ(body.size(), 2u);
    const u8 cut[] = {0x80, 0x80};  // half a number, which frame_inflate refuses
    EXPECT_EQ(body_size(cut, 256), 0u);
    EXPECT_FALSE(frame_inflate(cut, 256, body));
}

TEST(Frame, InflateRejectsLies) {
    std::span<const u8> body;
    const u8 below_threshold[] = {10, 1, 2, 3};  // claims 10 inflated bytes with threshold 256
    EXPECT_FALSE(frame_inflate(below_threshold, 256, body));
    const u8 garbage[] = {0x80, 0x04, 1, 2, 3, 4};  // claims 512 bytes, not a zlib stream
    EXPECT_FALSE(frame_inflate(garbage, 256, body));
    const u8 empty_stored[] = {0};
    EXPECT_FALSE(frame_inflate(empty_stored, 256, body));
}

namespace {
struct Tiny {  // a packet of n bytes that promises at most 20
    static constexpr u32 kId = 0x36;
    u8 n;
    usize bound() const { return 20; }
    u8* encode(u8* p) const {
        std::memset(p, 0xAB, n);
        return p + n;
    }
};
struct Brim {  // the largest bound that still gets the short header with the marker, used in full
    static constexpr u32 kId = 0x01;
    usize bound() const { return kShortBody - 2; }
    u8* encode(u8* p) const { return p + (kShortBody - 2); }
};
}  // namespace

TEST(Frame, TinyPacketsGetAOneByteLength) {
    // A packet whose bound says it stays tiny is framed the way vanilla frames it: one length
    // byte, not the padded three. (Every byte is paid for in AES once per viewer.)
    base::ByteBuf out;
    write_packet(out, kNoCompression, Tiny{9});
    ASSERT_EQ(out.len, 1u + 1 + 9);
    EXPECT_EQ(out.data[0], 10);  // length: id + payload
    EXPECT_EQ(out.data[1], 0x36);
    out.clear();
    write_packet(out, 256, Tiny{9});
    ASSERT_EQ(out.len, 1u + 1 + 1 + 9);
    EXPECT_EQ(out.data[0], 11);  // length: marker + id + payload
    EXPECT_EQ(out.data[1], 0);   // stored, not deflated
    EXPECT_EQ(out.data[2], 0x36);
    std::span<const u8> frame, body;
    u32 used = 0;
    ASSERT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, frame, used), FrameStatus::Ok);
    EXPECT_EQ(used, out.len);
    ASSERT_TRUE(frame_inflate(frame, 256, body));
    EXPECT_EQ(body.size(), 10u);

    // A threshold its bound could reach: back to the long header, and compressed when it does.
    for (const u8 n : {u8{3}, u8{20}}) {
        out.clear();
        write_packet(out, 16, Tiny{n});
        ASSERT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, frame, used), FrameStatus::Ok);
        EXPECT_EQ(used, out.len);
        EXPECT_EQ(frame[0] == 0, n + 1 < 16) << "stored below the threshold, deflated from it on";
        ASSERT_TRUE(frame_inflate(frame, 16, body));
        ASSERT_EQ(body.size(), n + 1u);
        EXPECT_EQ(body[0], 0x36);
    }
    // The largest bound that still fits one byte with the marker, filled to the brim.
    out.clear();
    write_packet(out, 256, Brim{});
    EXPECT_EQ(out.data[0], 126);
    ASSERT_EQ(frame_split(out.data, out.data + out.len, kMaxFrame, frame, used), FrameStatus::Ok);
    EXPECT_EQ(used, out.len);
}
