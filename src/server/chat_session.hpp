// SPDX-License-Identifier: GPL-3.0-or-later
// Secure chat - docs/conventions/chat.md. What a player's client signs of what it says, how that is checked, and what goes with
// it to those who read it, whose clients check it again. Read from the 26.3 jar, class by class (net.minecraft.network.chat):
//
//   Session       RemoteChatSession, ProfilePublicKey, SignedMessageChain with its Decoder: a player's key, and where in the
//                 chain of its messages it is. The player's own, wherever it goes.
//   Signed        PlayerChatMessage of a message that is signed: its link, its body, its signature.
//   Window        LastSeenMessagesValidator: the signed messages a client was sent, and what it said it has seen of them.
//   Relay         a line of chat on its way to the players of one game. A client has the last 128 signatures it was shown by
//                 number (MessageSignatureCache), and what the sender of a line had seen is said in those numbers - so that a
//                 line is other bytes for each who reads it. Not for each: players who were sent the same lines have the same
//                 list, and one that joined later has the front part of it. So a list is kept once for all who have it, what a
//                 line says in its numbers and what becomes of it is worked out once a list, and a recipient costs a copy.
//
// None of it is shared: a game has a Relay, in which a signature is a number of that game's (Signatures); what crosses to another
// game carries the bytes.
#pragma once

#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "crypto/rsa.hpp"
#include "proto/packets.hpp"

namespace server::chat {

inline constexpr u32 kNone = ~0u;
inline constexpr u32 kSeen = 20;           // LastSeenMessages.LAST_SEEN_MESSAGES_MAX_LENGTH
inline constexpr u32 kKnown = 128;         // MessageSignatureCache.DEFAULT_CAPACITY
inline constexpr u32 kMostTracked = 4096;  // sendPlayerChatMessage: "if (trackedMessagesCount > 4096) disconnect(...)"
using Signature = std::array<u8, proto::cb::PlayerChatTail::kSignature>;  // MessageSignature

// ---------------------------------------------------------------------------- what is signed

struct Signed {
    // SignedMessageLink: whose it is, of which of its sessions, and the how-manieth of that.
    Uuid sender{}, session{};
    i32 index = 0;
    // SignedMessageBody. The time is the sender's word, and any number.
    i64 sent_ms = 0, salt = 0;
    std::string content;
    std::vector<Signature> seen;  // LastSeenMessages: at most kSeen
    Signature signature{};

    // hasExpiredServer: "now.isAfter(this.timeStamp().plus(MESSAGE_EXPIRES_AFTER_SERVER))", five minutes. It is passed on all the
    // same - a client shows it as not secure after seven -, and the log says so.
    bool expired(i64 now_ms) const { return java_sub(now_ms, i64{5 * 60 * 1000}) > sent_ms; }
    // PlayerChatMessage.updateSignature: the bytes that are signed.
    std::vector<u8> payload() const;
};

// ProfilePublicKey.Data.signedPayload: what Mojang signs of a player's key.
std::vector<u8> key_payload(const Uuid& player, const proto::sb::ChatSessionUpdate& update);

// SignedMessageChain.DecodeException, and what the sender is told.
enum class Fault : u8 { kNothing, kMissingKey, kExpiredKey, kChainBroken, kOutOfOrder, kInvalidSignature };
std::string_view fault_key(Fault fault);

class Session {
  public:
    // `key` is `update.key`, read; that Mojang signed it is the caller's to have asked.
    Session(const Uuid& player, const proto::sb::ChatSessionUpdate& update, std::shared_ptr<const crypto::RsaPublicKey> key);

    // ProfilePublicKey.Data.equals
    bool has_key_of(const proto::sb::ChatSessionUpdate& update) const;
    i64 expires_ms() const { return expires_ms_; }
    // RemoteChatSession.asData, as it goes to every client.
    std::span<const u8> told() const { return told_; }

    // SignedMessageChain.Decoder.unpack: `m` has its body; it is given its link and its signature (null: there is none). A
    // message that is wrong in itself breaks the chain: nothing this session says afterwards is believed.
    Fault unpack(Signed& m, const u8* signature, i64 now_ms);
    void break_chain() { next_ = kBroken; }  // setChainBroken

  private:
    static constexpr i32 kBroken = -1;
    Uuid player_, id_;
    i64 expires_ms_;
    std::shared_ptr<const crypto::RsaPublicKey> key_;
    std::vector<u8> told_;
    i32 next_ = 0;     // nextLink's index
    i64 last_ms_ = 0;  // lastTimeStamp: "Instant.EPOCH"
};

// Of a session as it is told (Session::told, and the roster's rows of those who are elsewhere): which it is - nought: there is
// none -, and what of it a client is sent now: nothing, once its key has expired (ServerPlayer.getChatSession).
Uuid session_id(std::span<const u8> told);
std::span<const u8> session_now(std::span<const u8> told, i64 now_ms);

// What a command's line has of this (CommandSigningContext.SignedArguments): each message argument by its name.
struct SignedArguments {
    struct One {
        std::string name;
        Uuid sender{};
        std::string content;
        std::shared_ptr<const Signed> proof;  // null: PlayerChatMessage.unsigned
    };
    std::vector<One> all;
    const One* find(std::string_view name) const {
        for (const One& one : all)
            if (one.name == name) return &one;
        return nullptr;
    }
};

// ---------------------------------------------------------------------------- what a game has of signatures

// The signatures that somebody of this game's still has a use for, each once: a number stands for one for as long as it is held.
class Signatures {
  public:
    Signatures();
    // The number of this one, held once more.
    u32 hold(const Signature& s);
    void hold(u32 id) { ++of_[id].holders; }
    void let_go(u32 id) {
        if (--of_[id].holders == 0) free(id);
    }
    const Signature& bytes(u32 id) const { return bytes_[id]; }
    // MessageSignature.checksum, Arrays.hashCode: its low byte, which is all of it that LastSeenMessages.computeChecksum keeps.
    u8 checksum(u32 id) const { return of_[id].checksum; }
    u32 held() const { return held_; }

    // The line that is told (Relay): which of what its sender had seen this is, if it is of it.
    struct Of {
        u32 holders = 0;
        u32 line = 0;
        u32 hash = 0;
        u8 place = 0;
        u8 checksum = 0;
    };
    Of& of(u32 id) { return of_[id]; }

  private:
    u32 hash_of(const Signature& s) const;
    void free(u32 id);
    void grow();

    std::vector<Signature> bytes_;
    std::vector<Of> of_;
    std::vector<u32> free_;
    std::vector<u32> table_;  // open addressing, a power of two, half full at the most
    u32 held_ = 0;
    u64 seed_;  // (whoever signs may try until it likes what comes out: not which of these it falls on)
};

// The ids of what a client says it has seen, oldest first: good until its window is touched again.
struct SeenIds {
    std::array<u32, kSeen> id;
    u32 n = 0;
};

// LastSeenMessagesValidator. False: the client is out of step with what it was sent, and is put out.
class Window {
  public:
    u32 tracked() const { return entries_.empty() ? kSeen : static_cast<u32>(entries_.size()) - from_; }
    void add_pending(u32 id, Signatures& s);
    bool apply_offset(u32 offset, Signatures& s);
    bool apply_update(const proto::sb::LastSeenUpdate& update, Signatures& s, SeenIds& seen);
    void clear(Signatures& s);

  private:
    friend class Relay;
    static constexpr u32 kEmpty = ~0u;
    // trackedMessages, from `from_` on: a signature's number twice, and one more for as long as it is pending. Without any there
    // are the twenty empty places it begins with, and no memory: who is sent nothing signed.
    std::vector<u32> entries_;
    u32 from_ = 0;
    u32 last_ = kNone;  // lastPendingMessage
};

// What a client was sent of the chat, beside its player's row: read and written for every recipient of every line.
struct Listener {
    u32 sent = 0;  // nextChatIndex: how many player_chat packets. The client counts along and leaves when the two disagree
    u32 list = 0;  // which of the lists of the last 128 signatures its client has (Relay)
    // It has come from another game and is not told yet what everybody heard meanwhile (Game::settle).
    bool catching_up = false;
    Window window;
};
// ...and the same on its way to another game, which has other numbers: the signatures themselves, each once.
struct Carried {
    // How far it has heard whom: of each player that ever signed a line in the game it left, the last of its session that this
    // client was told, at the most.
    struct Heard {
        u32 seat = 0;  // the speaker's, which is the server's
        Uuid player{}, session{};
        i32 index = -1;
    };
    std::vector<Heard> heard;
    u32 sent = 0;
    std::vector<Signature> signatures;
    std::vector<u32> list;     // places in `signatures`
    std::vector<u32> entries;  // Window's, with places for numbers
    u32 last = kNone;
};

// ---------------------------------------------------------------------------- a line, and those who read it

// Who says a line, as the clients of this game know it (Game::speaker).
struct Speaker {
    u32 seat = kNone;      // kNone: nobody has heard of it, or it has left
    Uuid session{};        // the session they were told it has; nought: none
    bool expired = false;  // ...whose key has run out: who has come since was told of none
};

// **No client is told a signed line of a session that is not behind the last one of that session it was told; where that cannot
// be known, the line goes without its proof.** To a client such a line is an error, and so is everything that player says from
// then on (SignedMessageValidator.KeyBased: validateChain, isChainValid); and so is a line without a signature of somebody who
// has a session. Both go as nobody's words (disguised_chat), which every client takes.
//
// How it is known: of each speaker (Spoken, by its seat) the last index that everybody here may have heard, and of the few who
// were told a later one apart - a whisper, a team's - which that was. What anybody here was told is at the most the larger of
// the two. There is room for a few; when it runs out, all of them count as told to everybody: what is forgotten is that
// somebody has *not* heard it. So a line that is not below that is behind the last one, whoever reads it, and by which road it
// came is of no matter. Who comes from another game brings its own (Carried::heard).
class Relay {
  public:
    enum class Reach : u8 {
        kEverybody,  // to everybody of the game
        kSome,       // to one, or a team
        kLate,       // to one who was between two games when everybody heard it
    };

    // The line that is told next: `tail` with the proof of it (null: it is not signed) - or as another game wrote it. False: a
    // record that is none.
    void begin(const proto::cb::PlayerChatTail& tail, const Signed* proof);
    bool begin(std::span<const u8> record);
    // ...and who says it, to whom. Until that is said it is nobody's.
    void said_by(const Speaker& speaker, Reach reach);
    // ...and as another game is to have it (MailKind::kChat, Tell::kTeamChat).
    std::span<const u8> record() const { return {record_.data, record_.len}; }
    bool is_signed() const { return head_.is_signed != 0; }
    Uuid sender() const;
    Uuid session() const { return {head_.session_hi, head_.session_lo}; }

    // ServerGamePacketListenerImpl.sendPlayerChatMessage, to the player in `seat`. False: its client has said nothing of the last
    // 4096 it was sent, and is to be put out (once the line is told).
    bool tell(Listener& to, u32 seat, base::ByteBuf& out, i32 threshold);
    // Whoever is told what it missed (Reach::kLate) is told it against what it brought: until this is said again, with null.
    void catch_up(Carried* with) { catching_ = with; }

    Signatures& signatures() { return signatures_; }
    Carried pack(const Listener& of, u32 seat) const;
    void unpack(const Carried& from, Listener& to);  // (...and `heard` of each whose session is the same here)
    // The player in `seat` was told that line of that session, or may have been.
    void heard(const Carried::Heard& what, u32 seat);
    void forget(Listener& gone);
    u32 lists() const { return lists_in_use_; }  // how many different ones there are

  private:
    // In front of a line's bytes: `before`, the signatures its sender had seen, `behind` (PlayerChatTail).
    struct Head {
        u64 session_hi = 0, session_lo = 0;
        i32 index = 0;
        u32 before = 0;
        u32 content = 0;  // bytes of the text, which stands in front of the last sixteen of `before`
        u32 shown = 0;    // bytes of the component that is shown instead of it; 0: none
        u32 type = 0;     // bytes of ChatType.Bound, the last of all
        u8 seen = 0;
        u8 is_signed = 0;
        u8 none[2] = {};
    };
    static_assert(sizeof(Head) == 40);

    // MessageSignatureCache, of all who have the same one.
    struct List {
        u32 listeners = 0;
        u32 n = 0;
        // What the line `line` made of it: the list it is afterwards, and where in packed_ the numbers are that it is said in.
        u32 line = 0, next = 0, at = 0, len = 0;
        std::array<u32, kKnown> ids;  // MessageSignatureCache.entries: the newest first
    };

    // How far a speaker's lines have been told (above). A hundred bytes a seat, from the first signed line on.
    struct Spoken {
        static constexpr u32 kApart = 7;
        Uuid player{}, session{};
        i32 all = -1;
        u32 n = 0;
        struct Apart {
            u32 seat;
            i32 index;
        } apart[kApart];

        i32 told(u32 seat) const {
            i32 index = all;
            for (u32 i = 0; i < n; ++i)
                if (apart[i].seat == seat) index = std::max(index, apart[i].index);
            return index;
        }
        void tell_all(i32 index);
        void tell(u32 seat, i32 index);
    };

    bool read();
    bool may_prove(const Listener& to, u32 seat, bool& again);
    void step(u32 list);
    void take_list(const std::array<u32, kKnown>& ids, u32 n, u32& index);
    void leave_list(u32 list);
    const base::ByteBuf& nobodys(i32 threshold);

    Signatures signatures_;
    std::deque<List> lists_ = std::deque<List>(1);  // 0: the empty one, which is nobody's to give back
    std::vector<u32> free_lists_;
    u32 lists_in_use_ = 1;

    // ---- the line
    base::ByteBuf record_;
    Head head_;
    std::span<const u8> before_, behind_;
    u32 line_ = 0;  // a count of the signed ones
    u32 own_ = kNone;
    std::array<u32, kSeen> seen_{};
    u32 seen_n_ = 0;
    Reach reach_ = Reach::kEverybody;
    // `proven_`: it is signed, in the session its readers know of; `plain_`: it is not, and its sender has none. Neither: it is
    // nobody's, whoever reads it.
    bool fits_ = false, proven_ = false, plain_ = false, has_nobodys_ = false;
    u32 speaker_ = 0;  // proven_: whose of spoken_
    base::ByteBuf packed_, nobodys_;
    // The lists this line has made, by a hash of a few of their entries: two that have become the same are one from then on.
    struct Made {
        u32 line = 0, list = 0;
    };
    std::array<Made, 256> made_{};
    std::vector<Spoken> spoken_;  // by the speaker's seat
    Carried* catching_ = nullptr;
};

}  // namespace server::chat
