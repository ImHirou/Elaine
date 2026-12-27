// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/mail.hpp"

namespace server {

namespace {

std::vector<u8> joined(std::span<const u8> bytes, std::span<const u8> more) {
    std::vector<u8> out;
    out.reserve(bytes.size() + more.size());
    out.insert(out.end(), bytes.begin(), bytes.end());
    out.insert(out.end(), more.begin(), more.end());
    return out;
}

}  // namespace

Mail::Mail(u32 owners, u32 ring_bytes, u32 there)
    : owners_(owners),
      there_((there | 1u << kHub) & (owners < 32 ? (1u << owners) - 1 : ~0u)),
      bells_(new base::Bell[owners]),
      floor_(owners, bells_.get(), there_),
      begun_(new Count[owners]),
      looped_(new Count[owners]),
      held_(new Count[owners]),
      rings_(new std::atomic<base::SpscBytes*>[static_cast<usize>(owners) * owners]()),
      boxes_(owners) {
    static_assert(kCallRing >= 4 * kMaxBytes);
    DCHECK(ring_bytes >= 4 * kMaxBytes);  // (a record is at most half a ring: base::SpscBytes::alloc)
    DCHECK(owners <= 32);
    for (u32 game = kHub + 1; game < owners; ++game)
        if (has(game)) make_ring(kHub, game, ring_bytes), make_ring(game, kHub, ring_bytes);
    for (u32 owner = 0; owner < owners; ++owner) {
        boxes_[owner].mail_ = this;
        boxes_[owner].owner_ = owner;
        boxes_[owner].out_.resize(owners);
    }
}

base::SpscBytes& Mail::make_ring(u32 from, u32 to, u32 bytes) {
    auto* const made = new base::SpscBytes(bytes);
    DCHECK(from != to && !ring(from, to));
    rings_[from * owners_ + to].store(made, std::memory_order_release);
    return *made;
}

// The parcels nobody read: of the records that are still in a ring. (Those that wait on a sender's
// list are freed with the list.) Every thread that sent or read has ended.
Mail::~Mail() {
    for (u32 from = 0; from < owners_; ++from) {
        for (u32 to = 0; to < owners_; ++to) {
            if (!ring(from, to)) continue;
            boxes_[from].flush();
            boxes_[to].read(from, kEverything, [](MailKind, std::span<const u8>, std::unique_ptr<Parcel>&) {});
        }
    }
    for (u32 i = 0; i < owners_ * owners_; ++i) delete rings_[i].load(std::memory_order_relaxed);
}

bool Mail::Box::push(u32 to, MailKind kind, Form form, u32 loop, std::span<const u8> bytes, std::span<const u8> more,
                     std::unique_ptr<Parcel>& parcel) {
    DCHECK(bytes.size() + more.size() <= kMaxBytes && (form != Form::kBytes) == (parcel != nullptr));
    base::SpscBytes* const its = mail_->ring(owner_, to);
    base::SpscBytes& ring = LIKELY(its != nullptr) ? *its : mail_->make_ring(owner_, to, kCallRing);
    const u32 n = static_cast<u32>(sizeof(Header) + (parcel ? sizeof(Parcel*) : 0) + bytes.size() + more.size());
    u8* rec = ring.alloc(n);
    if (UNLIKELY(!rec)) return false;
    const Header h{static_cast<u16>(kind), form, loop};
    std::memcpy(rec, &h, sizeof h);
    rec += sizeof h;
    if (parcel) {
        Parcel* raw = parcel.release();  // the ring's from here: whoever reads the record owns it
        std::memcpy(rec, &raw, sizeof raw);
        rec += sizeof raw;
    }
    if (!bytes.empty()) std::memcpy(rec, bytes.data(), bytes.size());
    if (!more.empty()) std::memcpy(rec + bytes.size(), more.data(), more.size());
    ring.commit();
    out_[to].unseen = true;
    return true;
}

void Mail::Box::send(u32 to, MailKind kind, std::span<const u8> bytes, std::span<const u8> more, std::unique_ptr<Parcel> parcel) {
    DCHECK(to != owner_ && has(to) && has(owner_));
    if (UNLIKELY(!has(to))) return;  // (a mistake of the sender's: what it sent is nobody's)
    ++sent_;
    Form form = parcel ? Form::kParcel : Form::kBytes;
    if (UNLIKELY(bytes.size() + more.size() > kMaxBytes)) {
        auto whole = std::make_unique<Whole>();
        whole->bytes = joined(bytes, more);
        whole->parcel = std::move(parcel);
        parcel = std::move(whole);
        bytes = {}, more = {};
        form = Form::kWhole;
    }
    Out& out = out_[to];
    // Behind what waits already, if anything does: a record never overtakes one sent before it.
    if (LIKELY(out.kept.empty()) && LIKELY(push(to, kind, form, loop_, bytes, more, parcel))) return;
    out.kept.push_back({kind, form, loop_, joined(bytes, more), std::move(parcel)});
}

void Mail::Box::flush() {
    for (u32 to = 0; to < out_.size(); ++to) flush(to);
}

void Mail::Box::flush(u32 to) {
    Out& out = out_[to];
    while (UNLIKELY(!out.kept.empty())) {
        Kept& k = out.kept.front();
        if (!push(to, k.kind, k.form, k.loop, k.bytes, {}, k.parcel)) break;
        out.kept.pop_front();
    }
    if (!out.unseen) return;
    out.unseen = false;
    mail_->ring(owner_, to)->publish();
    mail_->bell(to).ring();
}

void Mail::Box::begin(u32 game, u32 loop) {
    DCHECK(owner_ == kHub && game != kHub);
    flush();
    mail_->begun_[game].value.store(loop, std::memory_order_release);
    mail_->bell(game).ring();
}

}  // namespace server
