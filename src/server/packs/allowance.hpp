// SPDX-License-Identifier: GPL-3.0-or-later
// What one reading of data packs may cost, all of the packs that are on together: bytes that are read, bytes that are kept of
// them, and steps of work. A pack is somebody else's: a kilobyte of it can ask for hours of a processor, or for more memory than
// there is.
//
// **Whoever does something for a pack says so first, and does not do it where that is refused** - in every loop whose length a
// pack decides, one inside another as well. One that has been refused is refused everything from there on, so whoever does not
// ask in time finds out with the next; and so is one whose server stops (`give_up`), which waits for nobody who reads.
//
// What is over a limit is a pack that is refused: the one that had the most of what ran out (whose), and the log says what of
// (why). docs/conventions/data-packs.md, "Limits", has the numbers and what they come to.
//
// One thread's.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <vector>

#include "base/types.hpp"

namespace server::packs {

class Allowance {
  public:
    enum Of : u8 { kRead, kKept, kSteps };
    // (A step is some ten nanoseconds: twenty seconds of one processor, at the longest. Five thousand functions of twenty lines
    // are a fortieth of that.)
    static constexpr std::array<u64, 3> kMost = {512u << 20, 256u << 20, 2'000'000'000};

    // `give_up`: set by whoever does not wait any longer; null: nobody does.
    explicit Allowance(const std::atomic<bool>* give_up = nullptr, std::array<u64, 3> most = kMost)
        : give_up_(give_up), most_(most) {}

    bool read(u64 bytes) { return take(kRead, bytes); }  // of a file, as it lies there and as it is unpacked
    bool keep(u64 bytes) { return take(kKept, bytes); }  // of memory, for as long as the reading takes or for good
    bool step(u64 n = 1) { return take(kSteps, n); }
    // What was kept since taken(kKept) was that is there no more.
    void back_to(u64 kept) { taken_[kKept] = std::min(taken_[kKept], kept); }

    // Whose what is taken from here on is: the pack's place among those that are read. The program's own (own_is) is no
    // stranger's number, and what is taken for it is counted for nobody.
    void of(usize pack) {
        own_ = pack == own_pack_;
        if (own_) return;
        pack_ = pack;
        if (pack >= by_pack_.size()) by_pack_.resize(pack + 1);
    }
    void own_is(usize pack) { own_pack_ = pack; }

    bool over() const { return over_ || given_up(); }  // nothing more is read
    bool given_up() const { return give_up_ && give_up_->load(std::memory_order_relaxed); }
    u64 taken(Of what) const { return taken_[what]; }

    // ---- where over() and not given_up()
    usize whose() const {
        usize most = 0;
        for (usize p = 0; p < by_pack_.size(); ++p)
            if (by_pack_[p][ran_out_] > by_pack_[most][ran_out_]) most = p;
        return most;
    }
    std::string why() const {
        if (!over_) return given_up() ? "the server stops" : "";
        if (ran_out_ == kSteps) return "it takes more work than is done for data packs";
        return std::string(ran_out_ == kRead ? "it holds more than the " : "what is kept of it is more than the ") +
               std::to_string(most_[ran_out_] >> 20) + (ran_out_ == kRead ? " MiB that are read of" : " MiB that are kept of") +
               " data packs";
    }

  private:
    bool take(Of what, u64 n) {
        if (UNLIKELY(over())) return false;
        if (own_) return true;
        if (UNLIKELY(n > most_[what] - taken_[what])) {
            by_pack_[pack_][what] += n;  // (whoever asks for all of it at once has had the most)
            over_ = true, ran_out_ = what;
            return false;
        }
        taken_[what] += n;
        by_pack_[pack_][what] += n;
        return true;
    }

    const std::atomic<bool>* give_up_;
    std::array<u64, 3> most_, taken_{};
    std::vector<std::array<u64, 3>> by_pack_{1};
    usize pack_ = 0, own_pack_ = ~usize{0};
    Of ran_out_ = kSteps;
    bool over_ = false, own_ = false;
};

}  // namespace server::packs
