// SPDX-License-Identifier: GPL-3.0-or-later
// Micro-benchmarks: the network hot paths here (what goes out: net_bench.cpp), the world in world_bench.cpp, entities in
// entity_bench.cpp. Usage: bench [filter-substring]
// BENCH_PACKS=<a folder or a .zip, one a line>: with those data packs, as a server that starts with them on: what a world of
// theirs costs is asked by `gen`.
// Numbers are only meaningful from an optimized build (preset `release` or `native`), on a quiet
// machine; compare before/after on the same machine and report both.
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

#include "bench.hpp"
#include "cfb8_batch.hpp"

#include "base/buf.hpp"
#include "crypto/cfb8.hpp"
#include "item/components.hpp"
#include "net/reactor.hpp"
#include "proto/body_limits.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "proto/varint.hpp"

#include "../tools/vanilla/with_packs.hpp"

using namespace benchmark;

namespace net {

// A reactor whose connections are in play and have no socket: what its backend does with what it has received, and what the
// game does that owns them - everything of a packet's way but the system's part, the cipher and the handler.
struct InboundBench {
    struct Nobody final : PreSink {
        void on_open(Reactor&, Conn&) override {}
        void on_frame(Reactor&, Conn&, std::span<const u8>) override {}
        void on_close(Reactor&, Conn&) override {}
    } nobody;
    Reactor r;

    static ReactorConfig config(u32 conns) {
        ReactorConfig rc;
        rc.max_conns = conns;
        rc.play_limits = proto::kPlayBodyLimits;
        return rc;
    }
    InboundBench(u32 conns, i32 threshold) : r(config(conns), nobody, 0) {
        for (Conn& c : r.conns_) {
            c.open = true;
            c.owner = 1;
            c.threshold = threshold;
            r.set_phase(c, Phase::Play);
        }
    }
    // A pass of the loop in which every connection has sent `sent`, and the drain behind it. Returns the bytes that came.
    u64 pass(std::vector<u8>& sent) {
        r.begin_pass();
        for (Conn& c : r.conns_) r.process(c, sent.data(), static_cast<u32>(sent.size()));
        r.publish_ports();
        base::SpscBytes& in = r.inbound(1);
        const u8* rec;
        u32 n;
        u64 came = 0;
        while (in.front(rec, n)) {
            came += n + rec[0];
            in.pop(n);
        }
        in.release();
        return came;
    }
};

}  // namespace net

int main(int argc, char** argv) {
    if (argc > 1) g_filter = argv[1];
    if (const char* packs = std::getenv("BENCH_PACKS"); packs && !with_packs(packs)) return 1;
    // The store of the stacks the benchmarks make: they all run on this thread.
    item::Patches stacks;
    item::ThreadPatches this_threads(stacks);
    std::mt19937 rng(1);

    // ---------------------------------------------------------------- varint
    {
        constexpr usize kN = 1 << 16;
        std::vector<u32> small(kN), mixed(kN);
        for (auto& v : small) v = rng() % 128;            // packet ids, small lengths
        for (auto& v : mixed) v = rng() >> (rng() % 32);  // block states, entity ids, ...
        std::vector<u8> buf(kN * 5 + 64);
        for (auto* set : {&small, &mixed}) {
            const char* tag = set == &small ? "1-byte" : "mixed";
            std::string name = std::string("varint encode (") + tag + ")";
            bench(name.c_str(), kN, "M values/s", [&] {
                u8* p = buf.data();
                for (u32 v : *set) p = proto::put_varint(p, v);
                g_sink = static_cast<u64>(p - buf.data());
            });
            u8* end = buf.data();
            for (u32 v : *set) end = proto::put_varint(end, v);
            std::memset(end, 0, 16);
            name = std::string("varint decode (") + tag + ")";
            bench(name.c_str(), kN, "M values/s", [&] {
                const u8* p = buf.data();
                u64 sum = 0;
                for (usize i = 0; i < kN; ++i) {
                    u32 v = 0;
                    p += proto::get_varint_fast(p, v);
                    sum += v;
                }
                g_sink = sum;
            });
        }
    }

    // ---------------------------------------------------------------- AES-CFB8
    {
        u8 key[16];
        for (auto& b : key) b = static_cast<u8>(rng());
        constexpr usize kLen = 16 * 1024;
        std::vector<std::vector<u8>> bufs(64, std::vector<u8>(kLen));
        std::vector<crypto::Cfb8> st(64);
        for (auto& s : st) s.init(key);

        bench("cfb8 encrypt, 1 stream", kLen, "MB/s", [&] { st[0].encrypt(bufs[0].data(), kLen); });
        bench("cfb8 decrypt, 1 stream (8 blocks parallel)", kLen, "MB/s", [&] { st[0].decrypt(bufs[0].data(), kLen); });
        for (usize n : {8u, 64u}) {
            std::vector<CipherJob> jobs;
            const std::string name = "cfb8 encrypt_batch, " + std::to_string(n) + " streams";
            bench(name.c_str(), static_cast<double>(kLen * n), "MB/s", [&] {
                jobs.clear();
                for (usize i = 0; i < n; ++i) jobs.push_back({&st[i], bufs[i].data(), kLen});
                encipher_all(jobs);
            });
        }
    }

    // ---------------------------------------------------------------- framing
    {
        base::ByteBuf out(1 << 20);
        const proto::cb::KeepAlive ka{0x1122334455667788ull};
        bench("frame small packet, no compression", 1000, "M packets/s", [&] {
            out.clear();
            for (int i = 0; i < 1000; ++i) proto::write_packet(out, proto::kNoCompression, ka);
            g_sink = out.len;
        });
        bench("frame small packet, threshold 256", 1000, "M packets/s", [&] {
            out.clear();
            for (int i = 0; i < 1000; ++i) proto::write_packet(out, 256, ka);
            g_sink = out.len;
        });

        // A chunk-sized body with realistic entropy: paletted indices are low-entropy, not constant.
        std::vector<u8> chunk(24 * 1024);
        for (auto& b : chunk) b = static_cast<u8>((rng() % 8 == 0) ? rng() : rng() % 4);
        bench("frame 24 KiB body, deflate", static_cast<double>(chunk.size()), "MB/s", [&] {
            out.clear();
            proto::frame_raw(out, 256, chunk);
            g_sink = out.len;
        });
        out.clear();
        proto::frame_raw(out, 256, chunk);
        if (selected("frame 24 KiB body, deflate"))
            std::printf("%-44s %12.1f %%\n", "  (compressed size of that body)",
                        100.0 * out.len / static_cast<double>(chunk.size()));

        // ...and back, as what a client sends is inflated: that body, and the most a kilobyte or two can hold.
        const auto inflate = [&](const char* name, usize size) {
            std::span<const u8> frame, body;
            u32 used = 0;
            if (proto::frame_split(out.data, out.data + out.len, proto::kMaxFrame, frame, used) != proto::FrameStatus::Ok) return;
            bench(name, static_cast<double>(size), "MB/s", [&] {
                proto::frame_inflate(frame, 256, body);
                g_sink = body.size() + body[body.size() - 1];
            });
        };
        inflate("inflate 24 KiB body", chunk.size());
        const std::vector<u8> noughts(proto::kMaxInflated - 8);
        out.clear();
        proto::frame_raw(out, 256, noughts);
        inflate("inflate 2 MiB of noughts", noughts.size());
    }

    // ---------------------------------------------------------------- a packet from its socket to its game
    {
        namespace id = proto::ids::play::sb;
        // What a client sends in a tick in which it runs: where it is and how it is turned, and that the tick has ended.
        std::vector<u8> tick;
        const auto packet = [&](u32 which, usize payload) {
            tick.insert(tick.end(), {static_cast<u8>(payload + 2), 0, static_cast<u8>(which)});  // (stored, not deflated)
            tick.insert(tick.end(), payload, 1);
        };
        static_assert(id::kMovePlayerPosRot < 128 && id::kClientTickEnd < 128);
        packet(id::kMovePlayerPosRot, 33);
        packet(id::kClientTickEnd, 0);
        for (const u32 clients : {1u, 500u}) {
            net::InboundBench inbound(clients, 256);
            const std::string name =
                "inbound: split, admit, copy, drain, " + std::to_string(clients) + (clients == 1 ? " client" : " clients");
            bench(name.c_str(), 2.0 * clients, "M packets/s", [&] { g_sink = inbound.pass(tick); });
        }
    }
    net_benchmarks();
    world_benchmarks();
    entity_benchmarks();
    item_benchmarks();
    nbt_benchmarks();
    game_benchmarks();
    command_benchmarks();
    physics_benchmarks();
    path_benchmarks();
    mind_benchmarks();
    gen_benchmarks();
    chat_benchmarks();
    waypoint_benchmarks();
    return 0;
}
