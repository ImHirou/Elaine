// SPDX-License-Identifier: GPL-3.0-or-later
// server/chat_session.hpp says what is here.
#include "server/chat_session.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <unordered_map>

#include "base/clock.hpp"
#include "proto/frame.hpp"
#include "text/text.hpp"

namespace server::chat {

using namespace proto;

// ---------------------------------------------------------------------------- what is signed

// "output.update(Ints.toByteArray(1)); link.updateSignature(output); body.updateSignature(output)": the link is the sender, the
// session and the index; the body the salt, "timeStamp.getEpochSecond()", the text's length in bytes and the text, how many
// signatures its sender had seen, and those.
std::vector<u8> Signed::payload() const {
    std::vector<u8> out(4 + 16 + 16 + 4 + 8 + 8 + 4 + content.size() + 4 + seen.size() * sizeof(Signature));
    u8* p = put_be32(out.data(), 1);
    p = put_uuid(put_uuid(p, sender), session);
    p = put_be32(p, static_cast<u32>(index));
    p = put_be64(p, static_cast<u64>(salt));
    p = put_be64(p, static_cast<u64>(sent_ms / 1000 - (sent_ms % 1000 < 0)));  // (Instant's seconds: rounded down)
    p = put_be32(p, static_cast<u32>(content.size()));
    p = put_bytes(p, content.data(), content.size());
    p = put_be32(p, static_cast<u32>(seen.size()));
    put_bytes(p, seen.data(), seen.size() * sizeof(Signature));
    return out;
}

// "buffer.putLong(profileId.getMostSignificantBits()).putLong(profileId.getLeastSignificantBits()).putLong(this.expiresAt.toEpochMilli())
// .put(keyBytes)"
std::vector<u8> key_payload(const Uuid& player, const sb::ChatSessionUpdate& update) {
    std::vector<u8> out(16 + 8 + update.key.size());
    put_bytes(put_be64(put_uuid(out.data(), player), static_cast<u64>(update.expires_at)), update.key.data(), update.key.size());
    return out;
}

std::string_view fault_key(Fault fault) {
    switch (fault) {
        case Fault::kMissingKey: return "chat.disabled.missingProfileKey";
        case Fault::kExpiredKey: return "chat.disabled.expiredProfileKey";
        case Fault::kChainBroken: return "chat.disabled.chain_broken";
        case Fault::kOutOfOrder: return "chat.disabled.out_of_order_chat";
        case Fault::kInvalidSignature: return "chat.disabled.invalid_signature";
        case Fault::kNothing: break;
    }
    return {};
}

Session::Session(const Uuid& player, const sb::ChatSessionUpdate& update, std::shared_ptr<const crypto::RsaPublicKey> key)
    : player_(player), id_(update.session), expires_ms_(update.expires_at), key_(std::move(key)), told_(update.encoded_bound()) {
    told_.resize(static_cast<usize>(update.encoded(told_.data()) - told_.data()));
}

// (What is told of a session is its id, and behind that the key's data, each part with its length: they are the same if the bytes
// are.)
bool Session::has_key_of(const sb::ChatSessionUpdate& update) const {
    std::vector<u8> other(update.encoded_bound());
    other.resize(static_cast<usize>(update.encoded(other.data()) - other.data()));
    return other.size() == told_.size() && std::equal(other.begin() + 16, other.end(), told_.begin() + 16);
}

Fault Session::unpack(Signed& m, const u8* signature, i64 now_ms) {
    if (!signature) return Fault::kMissingKey;
    if (expires_ms_ < now_ms) return Fault::kExpiredKey;  // "this.expiresAt.isBefore(Instant.now())"
    if (next_ == kBroken) return Fault::kChainBroken;
    if (m.sent_ms < last_ms_) {
        break_chain();
        return Fault::kOutOfOrder;
    }
    last_ms_ = m.sent_ms;
    m.sender = player_, m.session = id_, m.index = next_;
    std::memcpy(m.signature.data(), signature, sizeof m.signature);
    if (!key_->verify(crypto::Digest::kSha256, m.payload(), m.signature)) {
        break_chain();
        return Fault::kInvalidSignature;
    }
    next_ = next_ == INT32_MAX ? kBroken : next_ + 1;  // SignedMessageLink.advance
    return Fault::kNothing;
}

Uuid session_id(std::span<const u8> told) {
    return told.size() < 24 ? Uuid{} : Uuid{load_be64(told.data()), load_be64(told.data() + 8)};
}

std::span<const u8> session_now(std::span<const u8> told, i64 now_ms) {
    return told.size() < 24 || static_cast<i64>(load_be64(told.data() + 16)) < now_ms ? std::span<const u8>() : told;
}

// ---------------------------------------------------------------------------- signatures

Signatures::Signatures() : seed_(base::now_ns() | 1) {}

u32 Signatures::hash_of(const Signature& s) const {
    u64 a, b;
    std::memcpy(&a, s.data(), sizeof a);
    std::memcpy(&b, s.data() + sizeof s / 2, sizeof b);
    u64 h = (a ^ seed_) * 0x9E3779B97F4A7C15ull;
    h = (h ^ h >> 32 ^ b) * (seed_ | 1);
    return static_cast<u32>(h >> 32);
}

u32 Signatures::hold(const Signature& s) {
    if (UNLIKELY(2 * (held_ + 1) > table_.size())) grow();
    const u32 hash = hash_of(s), mask = static_cast<u32>(table_.size()) - 1;
    u32 at = hash & mask;
    for (; table_[at] != kNone; at = (at + 1) & mask) {
        const u32 id = table_[at];
        if (of_[id].hash != hash || std::memcmp(bytes_[id].data(), s.data(), sizeof s) != 0) continue;
        ++of_[id].holders;
        return id;
    }
    u32 id;
    if (!free_.empty()) {
        id = free_.back();
        free_.pop_back();
        bytes_[id] = s;
    } else {
        id = static_cast<u32>(bytes_.size());
        bytes_.push_back(s);
        of_.emplace_back();
    }
    // Arrays.hashCode: "result = 31 * result + element", from 1, of signed bytes - of which the low byte needs the low bytes
    // alone.
    u8 sum = 1;
    for (const u8 b : s) sum = static_cast<u8>(31 * sum + b);
    of_[id] = {.holders = 1, .line = 0, .hash = hash, .place = 0, .checksum = sum};
    table_[at] = id;
    ++held_;
    return id;
}

void Signatures::grow() {
    table_.assign(std::max<usize>(64, table_.size() * 2), kNone);
    const u32 mask = static_cast<u32>(table_.size()) - 1;
    for (u32 id = 0; id < of_.size(); ++id) {
        if (of_[id].holders == 0) continue;
        u32 at = of_[id].hash & mask;
        while (table_[at] != kNone) at = (at + 1) & mask;
        table_[at] = id;
    }
}

// Out of the table, and whoever stands behind it because its place was taken moves up.
void Signatures::free(u32 id) {
    const u32 mask = static_cast<u32>(table_.size()) - 1;
    u32 gap = of_[id].hash & mask;
    while (table_[gap] != id) gap = (gap + 1) & mask;
    for (u32 at = (gap + 1) & mask; table_[at] != kNone; at = (at + 1) & mask) {
        const u32 home = of_[table_[at]].hash & mask;
        if (((at - home) & mask) < ((at - gap) & mask)) continue;  // (its place is behind the gap: it stays)
        table_[gap] = table_[at];
        gap = at;
    }
    table_[gap] = kNone;
    free_.push_back(id);
    --held_;
}

// ---------------------------------------------------------------------------- what a client says it has seen

void Window::add_pending(u32 id, Signatures& s) {
    if (id == last_) return;  // "if (message.equals(this.lastPendingMessage)) return"
    if (entries_.empty()) entries_.assign(kSeen, kEmpty);
    entries_.push_back(id << 1 | 1);
    s.hold(id);
    // (Held for itself: who comes later may have the number of one that is let go.)
    s.hold(id);
    if (last_ != kNone) s.let_go(last_);
    last_ = id;
}

bool Window::apply_offset(u32 offset, Signatures& s) {
    const u32 most = tracked() - kSeen;
    if (static_cast<i32>(offset) < 0 || offset > most) return false;
    if (offset == 0) return true;
    for (u32 i = from_; i < from_ + offset; ++i)
        if (entries_[i] != kEmpty) s.let_go(entries_[i] >> 1);
    from_ += offset;
    if (from_ >= entries_.size() / 2) {
        entries_.erase(entries_.begin(), entries_.begin() + from_);
        from_ = 0;
    }
    return true;
}

bool Window::apply_update(const sb::LastSeenUpdate& update, Signatures& s, SeenIds& seen) {
    seen.n = 0;
    if (!apply_offset(update.offset, s)) return false;
    if (update.acknowledged >> kSeen) return false;  // "update.acknowledged().length() > this.lastSeenCount"
    u8 sum = 1;
    for (u32 i = 0; i < kSeen && !entries_.empty(); ++i) {
        u32& entry = entries_[from_ + i];
        if (update.acknowledged >> i & 1) {
            if (entry == kEmpty) return false;  // "unknown or previously ignored"
            entry &= ~1u;
            seen.id[seen.n++] = entry >> 1;
            sum = static_cast<u8>(31 * sum + s.checksum(entry >> 1));
        } else if (entry != kEmpty) {
            if (!(entry & 1)) return false;  // "ignored previously acknowledged message"
            s.let_go(entry >> 1);
            entry = kEmpty;
        }
    }
    if (entries_.empty() && update.acknowledged != 0) return false;
    // LastSeenMessages.Update.verifyChecksum: 0 is "not checked", which a list that comes to 0 says as 1.
    return update.checksum == 0 || update.checksum == (sum == 0 ? 1 : sum);
}

void Window::clear(Signatures& s) {
    for (u32 i = from_; i < entries_.size(); ++i)
        if (entries_[i] != kEmpty) s.let_go(entries_[i] >> 1);
    if (last_ != kNone) s.let_go(last_);
    entries_.clear();
    from_ = 0, last_ = kNone;
}

// ---------------------------------------------------------------------------- a line

void Relay::begin(const cb::PlayerChatTail& tail, const Signed* proof) {
    Head h;
    record_.clear();
    const usize seen = proof ? std::min<usize>(proof->seen.size(), kSeen) : 0;
    u8* const start = record_.reserve(sizeof h + tail.before_bound() + seen * sizeof(Signature) + tail.behind_bound());
    u8* const before = start + sizeof h;
    u8* p = tail.before(before);
    h.before = static_cast<u32>(p - before);
    h.content = static_cast<u32>(tail.content.size());
    if (proof) {
        h.is_signed = 1;
        h.session_hi = proof->session.hi, h.session_lo = proof->session.lo;
        h.index = proof->index;
        h.seen = static_cast<u8>(seen);
        p = put_bytes(p, proof->seen.data(), seen * sizeof(Signature));
    }
    const u8* const behind = p;
    p = tail.behind(p);
    h.shown = static_cast<u32>(tail.unsigned_content.size());
    h.type = static_cast<u32>(p - behind) - 2 - h.shown;  // (behind a flag, what is shown, and the filter's)
    std::memcpy(start, &h, sizeof h);
    record_.commit(p);
    [[maybe_unused]] const bool ok = read();
    DCHECK(ok);
}

bool Relay::begin(std::span<const u8> record) {
    record_.clear();
    record_.append(record.data(), record.size());
    return read();
}

// The line's parts out of record_, and what its signatures are here.
bool Relay::read() {
    // (Those of the line before this are held until now: whoever tells a line does so more than once.)
    if (own_ != kNone) signatures_.let_go(own_);
    for (u32 i = 0; i < seen_n_; ++i) signatures_.let_go(seen_[i]);
    own_ = kNone, seen_n_ = 0;
    fits_ = proven_ = plain_ = has_nobodys_ = false;
    before_ = behind_ = {};
    packed_.clear();
    head_ = {};
    if (record_.len < sizeof head_) return false;
    std::memcpy(&head_, record_.data, sizeof head_);
    const usize seen = usize{head_.seen} * sizeof(Signature), rest = record_.len - sizeof head_;
    const usize link = 16 + varint_size(static_cast<u32>(head_.index)) + 1;  // (its sender, its index, whether it is signed)
    if (head_.seen > kSeen || head_.before < link + (head_.is_signed ? sizeof(Signature) : 0) + head_.content + 16 ||
        head_.before + seen + 2 + head_.shown + head_.type != rest) {
        head_ = {};
        return false;
    }
    before_ = {record_.data + sizeof head_, head_.before};
    const u8* const signatures = before_.data() + before_.size();
    behind_ = {signatures + seen, rest - head_.before - seen};
    // (However its recipient has what its sender had seen. A name has a bound, and so has what a line shows: they fit by far.)
    fits_ = fits_stored(before_.size() + behind_.size() + 1 + kSeen * (1 + sizeof(Signature)));
    if (!head_.is_signed) return true;

    const auto one = [&](const u8* at) {
        Signature s;
        std::memcpy(s.data(), at, sizeof s);
        return signatures_.hold(s);
    };
    ++line_;
    own_ = one(before_.data() + link);
    signatures_.of(own_).line = line_;
    signatures_.of(own_).place = kSeen;
    for (; seen_n_ < head_.seen; ++seen_n_) {
        const u32 id = seen_[seen_n_] = one(signatures + seen_n_ * sizeof(Signature));
        Signatures::Of& of = signatures_.of(id);
        if (of.line == line_) continue;  // (twice: its place is the first)
        of.line = line_;
        of.place = static_cast<u8>(seen_n_);
    }

    return true;
}

// Everybody may have heard as far as this: what somebody heard apart is no news any more, but for what is further on.
void Relay::Spoken::tell_all(i32 index) {
    if (index <= all) return;
    all = index;
    u32 kept = 0;
    for (u32 i = 0; i < n; ++i)
        if (apart[i].index > all) apart[kept++] = apart[i];
    n = kept;
}

void Relay::Spoken::tell(u32 seat, i32 index) {
    if (index <= all) return;
    for (u32 i = 0; i < n; ++i) {
        if (apart[i].seat != seat) continue;
        apart[i].index = std::max(apart[i].index, index);
        return;
    }
    if (n < kApart) {
        apart[n++] = {seat, index};
        return;
    }
    // (No room to say who has not heard it: then nobody has not.)
    for (const Apart& one : apart) index = std::max(index, one.index);
    tell_all(index);
}

void Relay::said_by(const Speaker& speaker, Reach reach) {
    reach_ = reach;
    proven_ = plain_ = false;
    if (speaker.seat == kNone || !fits_) return;
    if (!head_.is_signed) {
        plain_ = speaker.session == Uuid{};
        return;
    }
    if (speaker.expired || !(speaker.session == session())) return;
    if (speaker.seat >= spoken_.size()) spoken_.resize(speaker.seat + 1);
    speaker_ = speaker.seat;
    Spoken& s = spoken_[speaker_];
    // (By its player and its session together: which UUID a session has is its client's own choice, and may be another's.)
    if (!(s.player == sender()) || !(s.session == session())) {
        s = {};
        s.player = sender(), s.session = session();
    }
    proven_ = reach == Reach::kLate || head_.index >= s.all;
    if (reach == Reach::kEverybody && proven_) s.tell_all(head_.index);
}

// The rule (the class's comment), for one of its readers - who is then told. `again`: it has heard this very line.
bool Relay::may_prove(const Listener& to, u32 seat, bool& again) {
    if (!proven_) return false;
    Spoken& s = spoken_[speaker_];
    const i32 index = head_.index;
    if (reach_ == Reach::kLate && catching_) {
        auto own = std::ranges::find_if(catching_->heard, [&](const Carried::Heard& h) {
            return h.seat == speaker_ && h.player == s.player && h.session == s.session;
        });
        if (own == catching_->heard.end()) own = catching_->heard.insert(own, {speaker_, s.player, s.session, -1});
        again = index == own->index;
        if (index <= own->index) return false;
        own->index = index;
    } else if (to.catching_up || index < s.all || (s.n > 0 && index < s.told(seat))) {
        return false;
    }
    if (reach_ != Reach::kEverybody) s.tell(seat, index);
    return true;
}

Uuid Relay::sender() const {
    return before_.size() < 16 ? Uuid{} : Uuid{load_be64(before_.data()), load_be64(before_.data() + 8)};
}

// The words without their proof: OutgoingChatMessage.Disguised.
const base::ByteBuf& Relay::nobodys(i32 threshold) {
    if (has_nobodys_) return nobodys_;
    has_nobodys_ = true;
    base::ByteBuf text;
    std::span<const u8> shown = behind_.subspan(1, head_.shown);
    if (shown.empty()) {
        const u8* const content = before_.data() + before_.size() - 16 - head_.content;
        text::Text::literal({reinterpret_cast<const char*>(content), head_.content}).encode(text);
        shown = {text.data, text.len};
    }
    std::vector<u8> body(kVarIntMaxBytes + shown.size() + head_.type);
    u8* p = put_varint(body.data(), cb::DisguisedChat::kId);
    p = put_bytes(p, shown.data(), shown.size());
    p = put_bytes(p, behind_.data() + behind_.size() - head_.type, head_.type);
    nobodys_.clear();
    if (!frame_raw(nobodys_, threshold, {body.data(), static_cast<usize>(p - body.data())})) nobodys_.clear();
    return nobodys_;
}

// "this.send(new ClientboundPlayerChatPacket(this.nextChatIndex++, ..., message.signedBody().pack(this.messageSignatureCache),
// ...)); if (signature == null) return; this.messageSignatureCache.push(message.signedBody(), signature); this.lastSeenMessages
// .addPending(signature); if (trackedMessagesCount > 4096) disconnect(...)"
bool Relay::tell(Listener& to, u32 seat, base::ByteBuf& out, i32 threshold) {
    // (One that no frame holds is not counted either: a client that misses a number closes its connection, handlePlayerChat.)
    if (UNLIKELY(!fits_)) return true;
    if (plain_) {
        static constexpr u8 kNothingSeen[] = {0};
        frame_stored(out, threshold, cb::PlayerChatTail::kId, to.sent++, before_, kNothingSeen, behind_);
        return true;
    }
    if (bool again = false; UNLIKELY(!may_prove(to, seat, again))) {
        if (again) return true;
        const base::ByteBuf& frame = nobodys(threshold);
        out.append(frame.data, frame.len);
        return true;
    }

    const u32 was = to.list;
    if (lists_[was].line != line_) step(was);
    const List& had = lists_[was];
    frame_stored(out, threshold, cb::PlayerChatTail::kId, to.sent++, before_, {packed_.data + had.at, had.len}, behind_);
    to.list = had.next;
    ++lists_[had.next].listeners;
    leave_list(was);
    to.window.add_pending(own_, signatures_);
    return to.window.tracked() <= kMostTracked;
}

// LastSeenMessages.pack and MessageSignatureCache.push for everybody who has this list.
//
// push: "queue = [lastSeen..., signature]; for (i = 0; !queue.isEmpty() && i < entries.length; ++i) { entry = entries[i];
// entries[i] = queue.removeLast(); if (entry != null && !newEntries.contains(entry)) queue.addFirst(entry); }" - so the newest
// stand in front, and what they push out moves back behind them, but for those that are among the new. Once nobody waits, the
// rest stay where they are.
void Relay::step(u32 list) {
    List& had = lists_[list];
    std::array<u32, kSeen + 1>
        at;  // MessageSignatureCache.pack: the first place each of those seen has (the last: the line's own)
    at.fill(kNone);
    u64 again[2] = {0, 0};  // the places of all that are of this line
    static_assert(kKnown <= 128);
    for (u32 i = 0; i < had.n; ++i) {
        const Signatures::Of& of = signatures_.of(had.ids[i]);
        if (LIKELY(of.line != line_)) continue;
        again[i >> 6] |= 1ull << (i & 63);
        if (at[of.place] == kNone) at[of.place] = i;
    }

    // LastSeenMessages.Packed: a number and one more, or 0 and the signature for one that this client was not shown.
    u8* p = packed_.reserve(1 + kSeen * (kVarIntMaxBytes + sizeof(Signature)));
    had.at = packed_.len;
    p = put_varint(p, seen_n_);
    for (u32 i = 0; i < seen_n_; ++i) {
        const u32 place = at[signatures_.of(seen_[i]).place];
        p = put_varint(p, place + 1);  // (kNone + 1 is 0)
        if (place == kNone) p = put_bytes(p, signatures_.bytes(seen_[i]).data(), sizeof(Signature));
    }
    packed_.commit(p);
    had.len = packed_.len - had.at;

    std::array<u32, kKnown> ids;
    u32 n = 0;
    ids[n++] = own_;
    for (u32 i = seen_n_; i-- > 0;) ids[n++] = seen_[i];
    u32 waiting = n, i = 0;
    for (; i < had.n && n < kKnown && waiting > 0; ++i) {
        if (again[i >> 6] >> (i & 63) & 1)
            --waiting;
        else
            ids[n++] = had.ids[i];
    }
    while (i < had.n && n < kKnown) ids[n++] = had.ids[i++];
    u32 next;
    take_list(ids, n, next);  // (`had` stays where it is: a deque)
    had.next = next;
    had.line = line_;
}

// The list that is these: one this line has made already, of players who had another until now, or a new one.
void Relay::take_list(const std::array<u32, kKnown>& ids, u32 n, u32& index) {
    const u32 hash = (n * 0x9E3779B1u ^ ids[n / 2] * 0x85EBCA77u ^ ids[n / 4] * 0xC2B2AE3Du ^ ids[n - 1] * 0x27D4EB2Fu) >> 24;
    Made& made = made_[hash];
    if (made.line == line_ && lists_[made.list].listeners > 0 && lists_[made.list].n == n &&
        std::equal(ids.begin(), ids.begin() + n, lists_[made.list].ids.begin())) {
        index = made.list;
        return;
    }
    if (free_lists_.empty()) {
        index = static_cast<u32>(lists_.size());
        lists_.emplace_back();
    } else {
        index = free_lists_.back();
        free_lists_.pop_back();
    }
    List& list = lists_[index];
    list.listeners = 0, list.line = 0, list.n = n;
    std::copy_n(ids.begin(), n, list.ids.begin());
    for (u32 i = 0; i < n; ++i) signatures_.hold(ids[i]);
    ++lists_in_use_;
    made = {line_, index};
}

void Relay::leave_list(u32 list) {
    if (list == 0) return;
    List& l = lists_[list];
    if (--l.listeners > 0) return;
    for (u32 i = 0; i < l.n; ++i) signatures_.let_go(l.ids[i]);
    l.n = 0;
    free_lists_.push_back(list);
    --lists_in_use_;
}

// ---------------------------------------------------------------------------- to another game

Carried Relay::pack(const Listener& of, u32 seat) const {
    Carried out;
    out.sent = of.sent;
    for (u32 speaker = 0; speaker < spoken_.size(); ++speaker)
        if (const i32 index = spoken_[speaker].told(seat); index >= 0)
            out.heard.push_back({speaker, spoken_[speaker].player, spoken_[speaker].session, index});
    std::unordered_map<u32, u32> places;  // of each number (a client that says nothing of what it has seen has four thousand)
    const auto place_of = [&](u32 id) {
        const auto [at, is_new] = places.try_emplace(id, static_cast<u32>(out.signatures.size()));
        if (is_new) out.signatures.push_back(signatures_.bytes(id));
        return at->second;
    };
    const List& list = lists_[of.list];
    for (u32 i = 0; i < list.n; ++i) out.list.push_back(place_of(list.ids[i]));
    const Window& w = of.window;
    for (u32 i = w.from_; i < w.entries_.size(); ++i) {
        const u32 entry = w.entries_[i];
        out.entries.push_back(entry == Window::kEmpty ? entry : place_of(entry >> 1) << 1 | (entry & 1));
    }
    if (w.last_ != kNone) out.last = place_of(w.last_);
    return out;
}

void Relay::unpack(const Carried& from, Listener& to) {
    forget(to);
    to.sent = from.sent;
    to.catching_up = true;
    std::vector<u32> ids;
    ids.reserve(from.signatures.size());
    for (const Signature& s : from.signatures) ids.push_back(signatures_.hold(s));
    if (!from.list.empty()) {
        std::array<u32, kKnown> list;
        const u32 n = static_cast<u32>(std::min<usize>(from.list.size(), kKnown));
        for (u32 i = 0; i < n; ++i) list[i] = ids[from.list[i]];
        take_list(list, n, to.list);
        ++lists_[to.list].listeners;
    }
    for (const u32 entry : from.entries) {
        if (entry == Window::kEmpty) {
            to.window.entries_.push_back(entry);
            continue;
        }
        const u32 id = ids[entry >> 1];
        signatures_.hold(id);
        to.window.entries_.push_back(id << 1 | (entry & 1));
    }
    if (from.last != kNone) signatures_.hold(to.window.last_ = ids[from.last]);
    for (const u32 id : ids) signatures_.let_go(id);
}

void Relay::heard(const Carried::Heard& what, u32 seat) {
    if (what.seat >= spoken_.size()) spoken_.resize(what.seat + 1);
    Spoken& s = spoken_[what.seat];
    if (!(s.player == what.player) || !(s.session == what.session)) {
        s = {};
        s.player = what.player, s.session = what.session;
    }
    s.tell(seat, what.index);
}

void Relay::forget(Listener& gone) {
    gone.window.clear(signatures_);
    leave_list(gone.list);
    gone = {};
}

}  // namespace server::chat
