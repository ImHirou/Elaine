// SPDX-License-Identifier: GPL-3.0-or-later
// Chat: what players say, to whom it goes, and in which packet.
//
// The rules are vanilla's, read from the 26.3 jar; each function names what it follows:
//   ServerGamePacketListenerImpl (handleChat, tryHandleChat, unpackAndApplyLastSeen, getSignedMessage,
//   handleMessageDecodeFailure, collectSignedArguments, collectUnsignedArguments, handleChatAck, handleChatSessionUpdate,
//   resetPlayerChatState, detectRateSpam),
//   SignedMessageChain.Decoder.unsigned, PlayerChatMessage,
//   OutgoingChatMessage, PlayerList (broadcastChatMessage, broadcastSystemMessage),
//   ServerPlayer (sendChatMessage, sendSystemMessage), ChatType.Bound, MinecraftServer.logChatMessage.
//
// Who has a chat session - a key that Mojang signed for it: on_chat_session - signs what it says, and it is said with that
// signature, which every client checks again; who has none, or no server that could check one, is PlayerChatMessage.unsigned:
// player_chat with no signature, index 0, the server's own time, salt 0 and an empty list of what its sender had seen. A client
// shows that with a "Not Secure" tag, and not at all when it is set to show secure chat only. Sessions, the chain of what one
// says, and how a line is told to many whose clients each have other signatures by number: server/chat_session.hpp.
//
// One message goes to many: everything of player_chat but its first field - a count the server
// keeps for each recipient - and, of one that is signed, that list, is encoded once and copied.
#include <algorithm>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/game.hpp"

#include PROTO_GEN_CHAT_TYPES_HPP

namespace server {

using namespace proto;
using text::Color;
using text::Text;

namespace {

constexpr u32 kSpamStep = 20;  // TickThrottler(20, 20 * <chat|command>-spam-threshold-seconds)
constexpr u8 kFull = sb::ClientInformation::kChatFull, kHidden = sb::ClientInformation::kChatHidden;

Text tr(std::string_view key) { return Text::translatable(key); }

}  // namespace

bool chat_allowed(std::string_view s) {
    for (usize i = 0; i < s.size(); ++i) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x20 || c == 0x7F) return false;
        if (c == 0xC2 && i + 1 < s.size() && static_cast<u8>(s[i + 1]) == 0xA7) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------- what comes in

// DedicatedServer.enforceSecureProfile
bool Game::enforces_secure_profile() const { return server::enforces_secure_profile(s_, shared_.services_keys()); }

// unpackAndApplyLastSeen: what its client says it has seen of the signed messages it was sent, held against those. Anything
// else is a client that is out of step, and it is put out. (One that was sent none has a window of twenty empty places.)
bool Game::chat_seen(u32 pi, const sb::LastSeenUpdate& update, chat::SeenIds& seen) {
    if (LIKELY(chat_to_[pi].window.apply_update(update, chat_relay_.signatures(), seen))) return true;
    LOG_WARN("failed to validate message acknowledgements from %s", players_[pi].name.c_str());
    kick(pi, tr("multiplayer.disconnect.chat_validation_failed"));
    return false;
}

// handleChatAck: LastSeenMessagesValidator.applyOffset - the same window, moved between messages.
void Game::on_chat_ack(u32 pi, u32 offset) {
    if (LIKELY(chat_to_[pi].window.apply_offset(offset, chat_relay_.signatures()))) return;
    LOG_WARN("failed to validate message acknowledgement offset from %s", players_[pi].name.c_str());
    kick(pi, tr("multiplayer.disconnect.chat_validation_failed"));
}

// A client shows a key as it joins, and another when that one is about to run out: every other day. One that has shown ten may
// show another a minute, and what is over that is passed over unread - reading a key costs more than anything else a client may
// send as often as it likes, and what is made of it is a line of the log. (Vanilla reads them all.)
bool Game::may_show_key(u32 pi) {
    constexpr u64 kOneInMs = 60'000, kAtOnce = 10;
    Player& p = players_[pi];
    const u64 from = std::max(p.keys_shown_ms, tick_ms_);
    if (LIKELY(from + kOneInMs <= tick_ms_ + kAtOnce * kOneInMs)) {
        p.keys_shown_ms = from + kOneInMs;
        return true;
    }
    if (!std::exchange(p.keys_passed_over, true))
        LOG_WARN("%s shows one chat key after another: they are passed over, but for one a minute", p.name.c_str());
    return false;
}

// handleChatSessionUpdate, resetPlayerChatState. False: no key (ByteBufCodecs.X509_RSA_PUBLIC_KEY: a packet that does not
// decode). What Mojang signed is looked at here, on this game's thread: once a login, some hundred microseconds
// (docs/conventions/chat.md, "What it costs").
bool Game::on_chat_session(u32 pi, const sb::ChatSessionUpdate& u) {
    Player& p = players_[pi];
    if (p.chat_session && p.chat_session->has_key_of(u)) return true;
    std::shared_ptr<const crypto::RsaPublicKey> key = crypto::RsaPublicKey::parse(u.key);
    if (!key) return false;
    if (p.chat_session && u.expires_at < p.chat_session->expires_ms()) {
        kick(pi, tr("multiplayer.disconnect.expired_public_key"));
        return true;
    }
    const std::shared_ptr<const ServicesKeys::Keys> mojangs = shared_.services_keys().look();
    if (!mojangs) {
        LOG_WARN("Ignoring chat session from %s due to missing Services public key", p.name.c_str());
        return true;
    }
    const std::vector<u8> payload = chat::key_payload(p.uuid, u);
    if (std::ranges::none_of(*mojangs, [&](const auto& k) { return k->verify(crypto::Digest::kSha1, payload, u.signature); })) {
        LOG_WARN("Failed to validate profile key of %s", p.name.c_str());
        kick(pi, tr("multiplayer.disconnect.invalid_public_key_signature"));
        return true;
    }
    p.chat_session = std::make_unique<chat::Session>(p.uuid, u, std::move(key));
    // "this.server.getPlayerList().broadcastAll(new ClientboundPlayerInfoUpdatePacket(EnumSet.of(INITIALIZE_CHAT),
    // List.of(player)))": the players of the other dimensions by the roster, whose row whoever joins them later is told.
    say_chat_session(p.uuid, p.chat_session->told());
    report_roster(pi, RosterWord::kChatSession);
    return true;
}

// ClientboundPlayerInfoUpdatePacket, INITIALIZE_CHAT: whose words are signed by which key - "player.getChatSession()", which is
// null once that has expired.
void Game::say_chat_session(const Uuid& whose, std::span<const u8> told) {
    const cb::PlayerChatSession entry{whose, chat::session_now(told, base::unix_ms())};
    broadcast(cb::PlayerInfoChat{{&entry, 1}});
}
void Game::tell_chat_session(u32 pi, const Uuid& whose, std::span<const u8> told) {
    const cb::PlayerChatSession entry{whose, chat::session_now(told, base::unix_ms())};
    send(pi, cb::PlayerInfoChat{{&entry, 1}});
}

// ...and those of everybody who is on the server, for one who joins it. (Vanilla has them in the packet its tab list comes in;
// here they are one of their own behind that, and none where nobody has any. Keys and signatures: nothing in it deflates.)
void Game::send_chat_sessions(u32 pi) {
    std::vector<cb::PlayerChatSession> all;
    const i64 now = base::unix_ms();
    const auto add = [&](const Uuid& whose, std::span<const u8> told) {
        if (const std::span<const u8> session = chat::session_now(told, now); !session.empty()) all.push_back({whose, session});
    };
    for (u32 i = 0; i < players_.size(); ++i)
        if (i != pi && players_[i].chat_session) add(players_[i].uuid, players_[i].chat_session->told());
    others_.each([&](const Roster::Row& row) { add(row.uuid, row.chat_session); });
    // (A session is less than a kilobyte with Mojang's keys, and less than five with any: some hundreds a frame.)
    constexpr usize kInOne = 256;
    for (usize from = 0; from < all.size(); from += kInOne) {
        const cb::PlayerInfoChat part{std::span(all).subspan(from, std::min(kInOne, all.size() - from))};
        base::ByteBuf body;
        u8* const start = body.reserve(kVarIntMaxBytes + part.bound());
        body.commit(part.encode(put_varint(start, cb::PlayerInfoChat::kId)));
        frame_raw_stored(out(pi), players_[pi].threshold, {body.data, body.len});
    }
}

// Who says a line, as this game's players know it: it is one of them, or has a row of the roster; its session as they were told
// it.
chat::Speaker Game::speaker(const Uuid& who) const {
    chat::Speaker out;
    std::span<const u8> told;
    for (u32 row = 0; row < players_.size() && out.seat == chat::kNone; ++row)  // (once a line: eight kilobytes at the most)
        if (ents_.uuid[row] == who) {
            out.seat = ents_.slot[row];
            if (players_[row].chat_session) told = players_[row].chat_session->told();
        }
    if (out.seat == chat::kNone) {
        out.seat = others_.seat_of(who);
        if (const Roster::Row* const row = others_.row(out.seat)) told = row->chat_session;
    }
    out.session = chat::session_id(told);
    out.expired = !told.empty() && chat::session_now(told, base::unix_ms()).empty();
    return out;
}

// TickThrottler.increment + isUnderThreshold, caught up to this tick, and detectRateSpam: whoever
// is over is put out, unless an operator. True: the player is gone.
bool Game::detect_spam(u32 pi, bool chat) {
    Player& p = players_[pi];
    u32& count = chat ? p.chat_spam : p.command_spam;
    u64& as_of = chat ? p.chat_spam_tick : p.command_spam_tick;
    count -= static_cast<u32>(std::min<u64>(count, tick_ - as_of));  // TickThrottler.tick: one less a tick
    as_of = tick_;
    count += kSpamStep;
    const u32 threshold = kSpamStep * (chat ? s_.chat_spam_threshold : s_.command_spam_threshold);
    if (threshold == 0 || count < threshold || find_op(p.uuid) != kNone) return false;  // (0: nobody is ever over it)
    kick(pi, tr("disconnect.spam"));
    return true;
}

// handleMessageDecodeFailure: "e.getComponent().copy().withStyle(ChatFormatting.RED)". (The log has the first of those in a row.)
void Game::chat_refused(u32 pi, std::string_view key) {
    if (!std::exchange(players_[pi].chat_refused, true))
        LOG_WARN("Failed to update secure chat state for %s: '%s'", players_[pi].name.c_str(), tr(key).plain().c_str());
    system_message(pi, tr(key).color(Color::kRed));
}

// getSignedMessage, "this.signedMessageDecoder.unpack(signature, body)": of who has no session the signature is not looked at,
// nor its time and its salt - it is unsigned, unless the server enforces that nothing is. The signature is checked here, on this
// game's thread: less than a hundred microseconds a line, as often as somebody may speak (docs/conventions/chat.md, "What it
// costs").
bool Game::unpack_chat(u32 pi, const u8* signature, i64 sent_ms, i64 salt, const chat::SeenIds& seen, ChatMessage& m) {
    Player& p = players_[pi];
    m.sender = p.uuid;
    chat::Fault fault = chat::Fault::kNothing;
    if (!p.chat_session) {
        if (enforces_secure_profile()) fault = chat::Fault::kMissingKey;
    } else {
        auto signed_ = std::make_shared<chat::Signed>();
        signed_->content = m.content;
        signed_->sent_ms = sent_ms, signed_->salt = salt;
        signed_->seen.reserve(seen.n);
        for (u32 i = 0; i < seen.n; ++i) signed_->seen.push_back(chat_relay_.signatures().bytes(seen.id[i]));
        const i64 now = base::unix_ms();
        fault = p.chat_session->unpack(*signed_, signature, now);
        if (fault == chat::Fault::kNothing && signed_->expired(now))
            LOG_WARN("Received expired chat: '%s'. Is the client/server system time unsynchronized?", m.content.c_str());
        m.proof = std::move(signed_);
    }
    if (fault != chat::Fault::kNothing) {
        chat_refused(pi, chat::fault_key(fault));
        return false;
    }
    p.chat_refused = false;
    return true;
}

// SignableCommand.of: the arguments of the line that are a message, as they were typed. "ArgumentVisitor.visitArguments(command,
// output, true)" stops at a redirect to the root: what stands behind `execute ... run` a client does not sign.
std::vector<Game::Signable> Game::signable(std::string_view line, u8 level) const {
    std::vector<Signable> out;
    cmd::Parsed parsed;
    commands_.parse(line, level, parsed);
    for (const cmd::Parsed::Step& s : parsed.steps) {
        if (s.has_value && s.value.type == cmd::Type::kMessage) out.push_back({commands_.node_name(s.node), s.value.text});
        if (commands_.goes_to_root(s.node)) break;
    }
    return out;
}

// performSignedChatCommand: collectSignedArguments, collectUnsignedArguments. A client with a key signs every message argument of
// its line and says which - those and no others; one without signs none. False: something is not as it should be, the player is
// told what, and the line is not run.
bool Game::sign_arguments(u32 pi, const sb::ChatCommand& c, std::string_view line, const chat::SeenIds& seen,
                          cmd::Source& source) {
    const std::vector<Signable> expected = signable(line, source.level);
    auto said = std::make_shared<chat::SignedArguments>();
    const auto unpack = [&](const Signable& argument, const u8* signature) {
        ChatMessage m;
        m.content = argument.text;
        if (!unpack_chat(pi, signature, c.timestamp, c.salt, seen, m)) return false;
        said->all.push_back({std::string(argument.name), m.sender, std::move(m.content), std::move(m.proof)});
        return true;
    };
    const auto mismatch = [&] {  // createSignedArgumentMismatchException
        LOG_WARN("Signed command mismatch between server and client ('%.*s')", static_cast<int>(line.size()), line.data());
        chat_refused(pi, "chat.disabled.invalid_command_signature");
        return false;
    };
    if (c.signatures == 0) {
        for (const Signable& argument : expected)
            if (!unpack(argument, nullptr)) return false;
    } else {
        // (One that is signed twice vanilla checks twice, up to eight times a line: no client does that, and it is wrong here.)
        if (c.signatures > expected.size() && players_[pi].chat_session) players_[pi].chat_session->break_chain();
        if (c.signatures > expected.size()) return mismatch();
        for (u32 i = 0; i < c.signatures; ++i) {
            const auto argument = std::ranges::find(expected, c.signed_names[i], &Signable::name);
            if (argument == expected.end()) {
                if (players_[pi].chat_session)
                    players_[pi].chat_session->break_chain();  // "this.signedMessageDecoder.setChainBroken()"
                return mismatch();
            }
            if (!unpack(*argument, c.signature[i])) return false;
        }
        for (const Signable& argument : expected)
            if (!said->find(argument.name)) return mismatch();
    }
    source.signing = std::move(said);
    return true;
}

// handleChat: what the sender has seen first, then tryHandleChat - the characters, whether the
// sender shows chat at all - then the message itself, to everyone, and the rate.
void Game::on_chat(u32 pi, const sb::Chat& c) {
    chat::SeenIds seen;
    if (!chat_seen(pi, c.last_seen, seen)) return;
    if (!chat_allowed(c.message)) {
        kick(pi, tr("multiplayer.disconnect.illegal_characters"));
        return;
    }
    if (chat_visibility_[pi] == kHidden) {  // (straight to the connection: its system messages are hidden too)
        text_scratch_.clear();
        tr("chat.disabled.options").color(Color::kRed).encode(text_scratch_);
        send(pi, cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}});
        return;
    }
    acted(pi);  // tryHandleChat
    ChatMessage m;
    m.content = c.message;  // (a copy: the packet is a view into the inflate buffer)
    if (!unpack_chat(pi, c.signature, c.timestamp, c.salt, seen, m)) return;
    broadcast_chat(m, reg::chat_type::kChat, display_name(pi));
    detect_spam(pi, true);
}

// ---------------------------------------------------------------------------- what goes out

// PlayerChatMessage.decoratedContent
Text Game::chat_content(const ChatMessage& m) { return m.decorated ? m.shown : Text::literal(m.content); }

// ChatType.Bound.decorate: the message as a client shows it - "<Steve> hello", "[Steve] hello",
// "Steve whispers to you: hello". Clients do this themselves from the chat type; the server
// does it for its log and for the console.
Text Game::decorate_chat(u32 chat_type, const Text& name, const Text* target, const Text& content) {
    namespace ct = proto::gen::chat_type;
    const ct::Decoration& d = ct::kChat[chat_type];
    Text out = Text::translatable(d.translation_key);
    for (u32 i = 0; i < d.count; ++i) {
        switch (d.params[i]) {
            case ct::kSender: out.arg(name); break;
            case ct::kTarget: out.arg(target ? *target : Text()); break;
            case ct::kContent: out.arg(content); break;
        }
    }
    // "Component.translatable(translationKey, parameters).withStyle(style)"
    if (!d.style.empty()) out.style({reinterpret_cast<const u8*>(d.style.data()), d.style.size()});
    return out;
}

// ComponentUtils.formatList(entities, Entity::getDisplayName): the one name, or all of them
// with grey commas between.
Text Game::join_names(const std::vector<u32>& slots) const {
    if (slots.size() == 1) return display_name(ents_.by_slot(slots[0]));
    Text names;
    for (usize i = 0; i < slots.size(); ++i) {
        if (i) names.append(Text::literal(", ").color(Color::kGray));
        names.append(display_name(ents_.by_slot(slots[i])));
    }
    return names;
}

// One message, as bytes ready to be handed to any number of players (deliver_chat): the line that chat_relay_
// tells, or - for a message that is nobody's - a whole disguised_chat frame in scratch_.
void Game::encode_chat(const ChatMessage& m, u32 chat_type, const Text& name, const Text* target, chat::Relay::Reach reach) {
    chat_name_.clear();
    name.encode(chat_name_);
    chat_target_.clear();
    if (target) target->encode(chat_target_);
    const cb::ChatTypeBound bound{chat_type, {chat_name_.data, chat_name_.len}, {chat_target_.data, chat_target_.len}};
    chat_shown_.clear();
    if (m.system()) {  // OutgoingChatMessage.Disguised: the content as it is shown, and no sender
        chat_content(m).encode(chat_shown_);
        scratch_.clear();
        try_write_packet(scratch_, s_.compression_threshold, cb::DisguisedChat{{chat_shown_.data, chat_shown_.len}, bound});
        return;
    }
    if (m.decorated) m.shown.encode(chat_shown_);
    cb::PlayerChatTail tail{m.sender, m.content, 0, {chat_shown_.data, chat_shown_.len}, bound};
    if (const chat::Signed* const proof = m.proof.get()) {
        tail.timestamp = proof->sent_ms, tail.salt = proof->salt;
        tail.index = static_cast<u32>(proof->index);
        tail.signature = proof->signature.data();
    } else {
        tail.timestamp = base::unix_ms();  // SignedMessageBody.unsigned: "Instant.now()"
    }
    chat_relay_.begin(tail, m.proof.get());
    chat_relay_.said_by(speaker(m.sender), reach);
}

// ServerPlayer.sendChatMessage: only to who shows the chat in full. sendPlayerChatMessage counts
// what it sends (nextChatIndex++, the packet's first field: the first is 0), and the client
// counts along.
void Game::deliver_chat(u32 pi, bool system) {
    if (!system) return chat_one(pi);
    if (chat_visibility_[pi] == kFull) out(pi).append(scratch_.data, scratch_.len);
}

void Game::chat_one(u32 pi) {
    if (chat_visibility_[pi] != kFull) return;
    if (UNLIKELY(!chat_relay_.tell(chat_to_[pi], ents_.slot[pi], out(pi), s_.compression_threshold)))
        unheard_from_.push_back(ents_.handle(pi));
}

// What a player of another game said, as that game wrote it (chat::Relay::record).
bool Game::begin_heard_chat(std::span<const u8> record, chat::Relay::Reach reach) {
    if (!chat_relay_.begin(record)) return false;
    chat_relay_.said_by(speaker(chat_relay_.sender()), reach);
    return true;
}
void Game::hear_chat(std::span<const u8> record) {
    if (!begin_heard_chat(record, chat::Relay::Reach::kEverybody)) return;
    for (u32 pi = 0; pi < players_.size(); ++pi) chat_one(pi);
}

// sendPlayerChatMessage: "if (trackedMessagesCount > 4096) this.disconnect(...)" - not where a line is told, for that walks the
// players.
void Game::kick_unheard() {
    for (const entity::Handle who : unheard_from_)
        if (const u32 pi = ents_.resolve(who); pi < players_.size() && chat_to_[pi].window.tracked() > chat::kMostTracked)
            kick(pi, tr("multiplayer.disconnect.too_many_pending_chats"));
    unheard_from_.clear();
}

// PlayerList.broadcastChatMessage: into the log - as "[Not Secure]" what is not signed, or is older than it may be
// (verifyChatTrusted) - and to everyone, the sender included.
void Game::broadcast_chat(const ChatMessage& m, u32 chat_type, const Text& name) {
    const bool trusted = m.proof && !m.proof->expired(base::unix_ms());
    LOG_INFO("%s%s", trusted ? "" : "[Not Secure] ", decorate_chat(chat_type, name, nullptr, chat_content(m)).plain().c_str());
    encode_chat(m, chat_type, name, nullptr, chat::Relay::Reach::kEverybody);
    const bool system = m.system();
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) deliver_chat(pi, system);
    // ...and to the players of the other dimensions, through the hub: a message that is nobody's
    // as the packet it is, a player's in its parts.
    if (system)
        tell_everyone(Tell::kChatFull);
    else if (chat_relay_.record().size() <= kMaxSaid)
        say(MailKind::kChat, chat_relay_.record());
}

// To one player (a whisper, and its echo to who whispered).
void Game::send_chat(u32 pi, const ChatMessage& m, u32 chat_type, const Text& name, const Text* target) {
    encode_chat(m, chat_type, name, target, chat::Relay::Reach::kSome);
    deliver_chat(pi, m.system());
}

// ...or to one who is in another dimension, by mail: it is there a loop later, and that dimension does not stand still for it.
void Game::mail_chat(const cmd::Named& to, const ChatMessage& m, u32 chat_type, const Text& name) {
    encode_chat(m, chat_type, name, nullptr, chat::Relay::Reach::kSome);
    Note note;
    note.kind = Note::kSays;
    note.to = Note::kWhoHas;
    note.who_hi = to.uuid.hi, note.who_lo = to.uuid.lo;
    note.whole = m.system() ? Note::kFrame : Note::kWords;
    send_note(note, m.system() ? std::span<const u8>(scratch_.data, scratch_.len) : chat_relay_.record());
}

// PlayerList.broadcastSystemMessage: the console (MinecraftServer.sendSystemMessage), and every
// player who takes system messages.
void Game::broadcast_system(const Text& message, u32 except) {
    LOG_INFO("%s", message.plain().c_str());
    text_scratch_.clear();
    message.encode(text_scratch_);
    scratch_.clear();
    if (!try_write_packet(scratch_, s_.compression_threshold, cb::SystemChatComponent{{text_scratch_.data, text_scratch_.len}}))
        return;
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi)
        if (pi != except && chat_visibility_[pi] != kHidden) out(pi).append(scratch_.data, scratch_.len);
    tell_everyone(Tell::kChatShown);  // (the players of the other dimensions: a loop later, by the hub)
}

}  // namespace server
