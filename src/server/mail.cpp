// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/mail.hpp"

namespace server {

Mail::Mail(u32 owners, u32 ring_bytes)
    : owners_(owners),
      bells_(new base::Bell[owners]),
      begun_(new Count[owners]),
      looped_(new Count[owners]),
      held_(new Count[owners]),
      boxes_(owners) {
    DCHECK(ring_bytes >= 4 * kMaxBytes);  // (a record is at most half a ring: base::SpscBytes::alloc)
    rings_.resize(static_cast<usize>(owners) * owners);
    for (u32 from = 0; from < owners; ++from)
        for (u32 to = 0; to < owners; ++to)
            if (from != to) rings_[from * owners + to] = std::make_unique<base::SpscBytes>(ring_bytes);
    for (u32 owner = 0; owner < owners; ++owner) {
        boxes_[owner].mail_ = this;
        boxes_[owner].owner_ = owner;
        boxes_[owner].out_.resize(owners);
    }
}

// The parcels nobody read: of the records that are still in a ring. (Those that wait on a sender's
// list are freed with the list.) Every thread that sent or read has ended.
Mail::~Mail() {
    for (u32 from = 0; from < owners_; ++from) {
        for (u32 to = 0; to < owners_; ++to) {
            if (from == to) continue;
            boxes_[from].flush();
            boxes_[to].read(from, kEverything, [](MailKind, std::span<const u8>, std::unique_ptr<Parcel>&) {});
        }
    }
}

bool Mail::Box::push(u32 to, MailKind kind, u32 loop, std::span<const u8> bytes, std::span<const u8> more,
                     std::unique_ptr<Parcel>& parcel) {
    base::SpscBytes& ring = mail_->ring(owner_, to);
    const u32 n = static_cast<u32>(sizeof(Header) + (parcel ? sizeof(Parcel*) : 0) + bytes.size() + more.size());
    u8* rec = ring.alloc(n);
    if (UNLIKELY(!rec)) return false;
    const Header h{static_cast<u16>(kind), static_cast<u16>(parcel ? 1 : 0), loop};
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
    DCHECK(to != owner_ && to < mail_->owners_ && bytes.size() + more.size() <= kMaxBytes);
    Out& out = out_[to];
    // Behind what waits already, if anything does: a record never overtakes one sent before it.
    if (LIKELY(out.kept.empty()) && LIKELY(push(to, kind, loop_, bytes, more, parcel))) return;
    std::vector<u8> whole(bytes.begin(), bytes.end());
    whole.insert(whole.end(), more.begin(), more.end());
    out.kept.push_back({kind, loop_, std::move(whole), std::move(parcel)});
}

void Mail::Box::flush() {
    for (u32 to = 0; to < out_.size(); ++to) {
        Out& out = out_[to];
        if (UNLIKELY(!out.kept.empty())) {
            while (out.kept_at < out.kept.size()) {
                Kept& k = out.kept[out.kept_at];
                if (!push(to, k.kind, k.loop, k.bytes, {}, k.parcel)) break;
                ++out.kept_at;
            }
            if (out.kept_at == out.kept.size()) {
                out.kept.clear();
                out.kept_at = 0;
            }
        }
        if (!out.unseen) continue;
        out.unseen = false;
        mail_->ring(owner_, to).publish();
        mail_->bell(to).ring();
    }
}

void Mail::Box::begin(u32 game, u32 loop) {
    DCHECK(owner_ == kHub && game != kHub);
    flush();
    mail_->begun_[game].value.store(loop, std::memory_order_release);
    mail_->bell(game).ring();
}

}  // namespace server
