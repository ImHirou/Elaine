// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/hub.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "base/platform.hpp"
#include "proto/packets.hpp"
#include "server/note.hpp"
#include "server/save/player_data.hpp"
#include "text/text.hpp"

namespace server {

using net::InHeader;
using net::InKind;
using net::OutKind;
using net::OutMsg;

static_assert(kHub == net::kHubOwner);

namespace {
// Whoever is told to go is told by a key of its client's language file: PlayerList.DUPLICATE_LOGIN_DISCONNECT_MESSAGE,
// removeAll, canPlayerLogin.
constexpr std::string_view kElsewhere = "multiplayer.disconnect.duplicate_login";
constexpr std::string_view kStopped = "multiplayer.disconnect.server_shutdown";
constexpr std::string_view kFull = "multiplayer.disconnect.server_full";
// ...and by BanPlayerCommands, BanIpCommands, MinecraftServer.kickUnlistedPlayers.
constexpr std::string_view kBannedNow = "multiplayer.disconnect.banned";
constexpr std::string_view kAddressBannedNow = "multiplayer.disconnect.ip_banned";
constexpr std::string_view kNotListed = "multiplayer.disconnect.not_whitelisted";
}  // namespace

// ---------------------------------------------------------------------------- the hub

Hub::Hub(const Settings& s, std::vector<std::unique_ptr<net::Reactor>>& reactors, Mail& mail, std::atomic<u32>& online,
         Console* console, const WorldInfo& world, base::Workers& io, Shared& shared, std::vector<Op> ops, RemoteConsole* remote)
    : s_(s),
      reactors_(reactors),
      box_(mail.box(kHub)),
      online_(online),
      console_(console),
      remote_(remote),
      info_(world),
      io_(io),
      shared_(shared),
      files_(io_, s.sync_chunk_writes),
      touched_(reactors.size(), 0),
      roster_(s.seats()),
      counts_(mail.owners()),
      seats_(s.seats()),
      spawn_(world.spawn),
      ops_(std::move(ops)),
      access_(shared.door().look()->access),
      access_files_(s),
      packs_(world.packs, world.kept.packs, io_, box_, &shared.burst()),
      kept_(world.kept),
      loops_(mail.owners()) {
    for (u32 owner = kHub + 1; owner < mail.owners(); ++owner)
        if (box_.has(owner)) games_.push_back(owner);
    DCHECK(is_game(kOverworldGame));
    conducting_ = s.tick_on_ping;
    if (access_.door_is_old) write_ |= kDoorFile;  // (what `white-list` is now: access.json)
}

Hub::~Hub() = default;

void Hub::post(u32 ri, const OutMsg& m) {
    net::Reactor& r = *reactors_[ri];
    while (UNLIKELY(!r.post(kHub, m))) {  // outbox full: the reactor is behind; let it catch up
        r.wake();
        std::this_thread::yield();
    }
    touched_[ri] = 1;
}

bool Hub::done() const {
    for (const u32 game : games_)
        if (!loops_[game].stopped) return false;
    return true;
}

void Hub::run(const std::atomic<bool>& stop) {
    base::Bell& bell = box_.bell();
    for (;;) {
        // The count first, then the look at everything it is rung for: base/bell.hpp.
        const u32 seen = bell.seen();
        if (UNLIKELY(stop.load(std::memory_order_relaxed))) begin_stop();
        pass(base::now_ns());
        if (done()) break;
        // Until it is rung - or until a loop is due that the games wait for. (Four times a second
        // at the least: nothing depends on it, and a ring that was lost would not hang the server.)
        // A server that nobody is on, and that has nothing to do, sleeps for as long as nobody rings.
        const u64 now = base::now_ns();
        if (next_begin_ > now) {
            bell.sleep(seen, next_begin_ - now);
        } else if (next_begin_ == 0) {
            const bool sound = sleeps() && now - stirred_ns_ > kWindsDownNs;
            if (sound) base::give_memory_back();
            bell.sleep(seen, sound ? base::Bell::kUntilRung : 250 * base::kNsPerMs);
        }
    }
    // What the games handed over as they stopped is on the disk before the reactors stop - and what was still being read of
    // the whitelist, and the names of the last second.
    packs_.finish();
    files_.finish();
    names_written_ns_ = 0;
    keep_access(base::now_ns());
    files_.finish();
    if (UNLIKELY(s_.tick_on_ping))  // (who counts ticks and finds one too many wants to know whose it was)
        LOG_INFO(
            "tick-on-ping: %u loops for a word, %u for who waits, %u for a ping without a word, %u beside a worker, %u by the "
            "clock",
            begun_for_[kAWord], begun_for_[kTime], begun_for_[kNoWord], begun_for_[kAtWork], begun_for_[kNobody]);
}

// Everything that is there for the hub, once: the reactors' records, the games' mail, the files its
// worker has read, the joins those let go on, the console, the loops that are due.
void Hub::pass(u64 now) {
    for (u32 ri = 0; ri < reactors_.size(); ++ri) drain(ri);
    for (const u32 game : games_) read_mail(game);
    io_.poll();
    advance_joins();
    if (UNLIKELY(!savings_.empty())) tend_savings();
    // Whoever is still joining when the server stops was turned away (begin_stop); when the last
    // connection that was on its way to a game has been handed over, the games are told to leave
    // their loops. (A game that waits to be led is begun with it: conduct.)
    if (UNLIKELY(stopping_) && !stop_sent_ && joining_.empty()) {
        for (const u32 game : games_) box_.send(game, MailKind::kStop);
        stop_sent_ = true;
    }
    // ...and when each has said that it has (kQuiet), nobody is sent from one to another any more:
    // whoever was is in the ring of the game it goes to (read_mail, above: a traveller stands before
    // its game's kQuiet). That is the hub's last word to them - a game turns away who arrived, and
    // what is kept of each comes back here to be written.
    if (UNLIKELY(stop_sent_) && !last_sent_) {
        bool quiet = true;
        for (const u32 game : games_) quiet &= loops_[game].quiet || loops_[game].stopped;
        if (quiet) {
            for (const u32 game : games_) box_.send(game, MailKind::kLast);
            last_sent_ = true;
        }
    }
    if (!stop_sent_) read_console();
    tend_packs();
    if (UNLIKELY(names_changed_)) tell_names();
    if (UNLIKELY(!started_)) start_games();
    watch_empty(now);
    watch_loops(now);
    conduct(now);
    keep_access(now);
    box_.flush();
    if (UNLIKELY(s_.tick_on_ping && std::exchange(asks_, false))) box_.asked_ticks().wait(), box_.ring_hub();
    io_.kick();
    for (u32 ri = 0; ri < reactors_.size(); ++ri) {
        if (touched_[ri]) reactors_[ri]->wake();
        touched_[ri] = 0;
    }
}

void Hub::drain(u32 ri) {
    net::Reactor& r = *reactors_[ri];
    base::ByteBuf* b;
    while (r.recycled(kHub).pop(b)) pool_.put(b);

    base::SpscBytes& in = r.inbound(kHub);
    const u8* rec;
    u32 n;
    bool any = false;
    while (in.front(rec, n)) {
        InHeader h;
        std::memcpy(&h, rec, sizeof h);
        const u8* payload = rec + sizeof h;
        const u32 plen = n - static_cast<u32>(sizeof h);
        const ConnId conn{ri, h.slot, h.gen};
        switch (h.kind) {
            case InKind::Join: on_join(ri, h, payload, plen); break;
            case InKind::Packet:
                // Nobody holds this connection's player yet: what it sends goes along with it. One
                // that sends more than is kept is closed. (None does: the reactor gives the hub 64
                // KiB of a connection, and keeps the rest for its game - Reactor::Port.)
                // (One that is being routed may be its game's already: that closes it, when it has it.)
                if (Joining* j = joining(conn); j && !j->strays.full && !j->strays.add(payload, plen)) {
                    LOG_WARN("%s sent too much before it was a player: its connection is closed", j->name.c_str());
                    if (j->state != Joining::kRouting) post(ri, {h.slot, h.gen, OutKind::SendClose, 0, nullptr});
                }
                break;
            case InKind::Leave: on_leave(conn); break;
            case InKind::Routed: on_routed(conn); break;
        }
        in.pop(n);
        any = true;
    }
    if (any) in.release();
}

void Hub::read_mail(u32 game) {
    box_.read(game, Mail::kEverything, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
        switch (kind) {
            case MailKind::kReady: loops_[game].ready = true; break;
            case MailKind::kLoopEnded: {
                LoopEnded ended;
                if (bytes.size() != sizeof ended) break;
                std::memcpy(&ended, bytes.data(), sizeof ended);
                loops_[game].waiting = true;
                loops_[game].due_ns = ended.due_ns;
                loops_[game].busy = ended.busy != 0;
                break;
            }
            case MailKind::kSet: on_set(game, bytes); break;
            case MailKind::kBar: on_bar(game, bytes); break;
            case MailKind::kLeft: {
                Left left;
                if (bytes.size() != sizeof left) break;
                std::memcpy(&left, bytes.data(), sizeof left);
                on_left(left, parcel);
                break;
            }
            case MailKind::kSave: {
                Save save;
                if (bytes.size() != sizeof save || !parcel || !keeps_players()) break;
                std::memcpy(&save, bytes.data(), sizeof save);
                files_.write(player_path({save.uuid_hi, save.uuid_lo}), static_cast<Bytes&>(*parcel).data);
                break;
            }
            case MailKind::kNotRead: {
                Save of;
                if (bytes.size() != sizeof of || !keeps_players()) break;
                std::memcpy(&of, bytes.data(), sizeof of);
                const std::string path = player_path({of.uuid_hi, of.uuid_lo});
                if (!parcel) {
                    set_aside(path, "whose it was joins as a new player", true);
                    break;
                }
                const std::string aside = unreadable_name(path);
                LOG_ERROR("not all of %s can be read (above): what it was is %s", path.c_str(), aside.c_str());
                files_.write(aside, static_cast<Bytes&>(*parcel).data);
                break;
            }
            case MailKind::kWorld:
                if (parcel) on_world(static_cast<const WorldState&>(*parcel));
                break;
            // What a game tells the whole server: to every other game, in the order it came here.
            case MailKind::kTell:
            case MailKind::kChat: say(game, kind, bytes, false); break;
            case MailKind::kClockSync: pass_on(game, kind, bytes); break;
            case MailKind::kRoster: on_roster(game, bytes); break;
            case MailKind::kTravel: {
                Travel travel;
                if (bytes.size() != sizeof travel || !parcel) break;
                std::memcpy(&travel, bytes.data(), sizeof travel);
                on_travel(game, travel, parcel);
                break;
            }
            // Entities on their way to another game: handed on as they came. The hub reads none of it - it is
            // in the way so that a server that stops knows of everything that is between two games.
            case MailKind::kCross: {
                if (!parcel) break;
                const u32 to = static_cast<const Crossers&>(*parcel).to;
                if (!is_game(to) || to == game) {
                    LOG_ERROR("entities from %u for %u, which is no game of theirs: dropped", game, to);
                    break;
                }
                box_.send(to, MailKind::kCrossed, {}, std::move(parcel));
                break;
            }
            // A word of one game for another: to the one it names, to all the others, or to wherever the player
            // it is about is by now.
            case MailKind::kNote: {
                Note note;
                if (bytes.size() < sizeof note) break;
                std::memcpy(&note, bytes.data(), sizeof note);
                if (note.to == Note::kEveryOther) {
                    pass_on(game, kind, bytes);
                } else if (note.to == Note::kWhoHas) {
                    const Uuid who{note.who_hi, note.who_lo};
                    // (To the game that wrote it too: the player may have come to it since. A note counts how
                    // often it was handed back - Note::hops - and is dropped by the game that has had enough.)
                    for (const Online& o : roster_)
                        if (o.here && o.uuid == who && !loops_[o.game].stopped) box_.send(o.game, kind, bytes);
                } else if (const u32 to = owner_of_dimension(note.to); is_game(to) && to != game && !loops_[to].stopped) {
                    box_.send(to, kind, bytes);
                }
                break;
            }
            case MailKind::kPacks: {
                PackTaken taken;
                if (parcel) {
                    if (!stopping_) packs_.ask(game, std::unique_ptr<PackRequest>(static_cast<PackRequest*>(parcel.release())));
                } else if (bytes.size() == sizeof taken) {
                    std::memcpy(&taken, bytes.data(), sizeof taken);
                    packs_.taken(game, taken);
                }
                break;
            }
            case MailKind::kKick: on_kick_returned(bytes); break;
            case MailKind::kFor: on_for_returned(game, bytes); break;
            case MailKind::kStopAsked: begin_stop(); break;
            case MailKind::kSaveAll:
            case MailKind::kSavedAll: on_save(game, kind, bytes); break;
            case MailKind::kQuiet: loops_[game].quiet = true; break;
            case MailKind::kStopped: loops_[game].stopped = true; break;
            default: break;
        }
    });
}

// ---------------------------------------------------------------------------- joins

Hub::Joining* Hub::joining(ConnId conn) {
    for (Joining& j : joining_)
        if (j.conn == conn) return &j;
    return nullptr;
}

std::string Hub::player_path(Uuid uuid) const { return info_.player_dir + "/" + text::uuid_string(uuid) + ".bin"; }

void Hub::refuse(ConnId conn, const net::JoinTransport& t, std::string_view key) {
    refuse(conn, t, text::Text::translatable(key));
}

void Hub::refuse(ConnId conn, const net::JoinTransport& t, const text::Text& why) {
    base::ByteBuf reason(256);
    why.encode(reason);
    base::ByteBuf* b = pool_.get(256);
    proto::write_packet(*b, t.threshold, proto::cb::DisconnectComponent{{reason.data, reason.len}});
    b->tag = net::buf_tag(kHub);
    post(conn.reactor, {conn.slot, conn.gen, OutKind::SendClose, 0, b});
}

// ServerConfigurationPacketListenerImpl.handleConfigurationFinished: canPlayerLogin once more - its login has asked it already
// (Prelogin::finish_login), of the lists as they were then - and the head of placeNewPlayer: what is kept of it.
void Hub::on_join(u32 ri, const InHeader& h, const u8* payload, u32 n) {
    const ConnId conn{ri, h.slot, h.gen};
    net::JoinTransport t;
    JoinInfo info;
    if (n < sizeof t) return;
    std::memcpy(&t, payload, sizeof t);
    if (!decode_join(payload + sizeof t, n - sizeof t, info)) return refuse(conn, t, "multiplayer.disconnect.generic");
    if (stopping_) return refuse(conn, t, kStopped);
    const Address from = address_of_remote(info.remote);
    if (const Refusal no = refusal(access_, ops_, info.uuid, from, wall_ms())) {
        LOG_INFO("%s (%s) is turned away: %s", info.name.c_str(), info.remote.c_str(), no.text().plain().c_str());
        return refuse(conn, t, no.text());
    }
    // A UUID is in the world once. Whoever is still on its way in under this profile is turned
    // away; whoever is here makes way - its game puts it out, which saves it, and what it had is
    // what the newcomer is given (Files answers from memory while a write is out).
    usize coming = 0;  // those on their way in who have no seat yet
    for (usize i = 0; i < joining_.size();) {
        const Joining& j = joining_[i];
        const bool seated = j.state == Joining::kRouting;  // (one that is being routed is in the roster)
        if (!seated && j.uuid == info.uuid) {
            refuse(j.conn, j.t, kElsewhere);
            joining_.erase(joining_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        coming += !seated;
        ++i;
    }
    bool waits = false;
    for (const Online& o : roster_) {
        if (!o.here || !(o.uuid == info.uuid)) continue;
        kick(o.conn, o.game, kElsewhere);
        waits = true;
        break;
    }
    // (Who makes way is not counted: its seat is the newcomer's, as it was when one thread did both.)
    if (online_count_ - (waits ? 1 : 0) + coming >= s_.max_players && !bypasses_limit(ops_, info.uuid))
        return refuse(conn, t, kFull);
    Joining& j = joining_.emplace_back();
    j.id = ++join_seq_;
    j.conn = conn;
    j.t = t;
    j.uuid = info.uuid;
    j.address = from;
    j.name = std::move(info.name);
    j.blob.assign(payload + sizeof t, payload + n);
    j.state = Joining::kWaits;
    if (!waits) begin_read(j);
}

// Somebody logs in under the profile of one that is here, or it may not be here any more: its game puts it out, and tells it
// `why`. One whose connection is still on its way to its game is put out when the game has it - a word that ran
// ahead of the player would find nobody.
void Hub::kick(ConnId conn, u32 game, std::string_view why) {
    if (Joining* j = joining(conn); j && j->state == Joining::kRouting) {
        j->kick = why;
        return;
    }
    box_.send_as(game, MailKind::kKick, Kick{conn}, {reinterpret_cast<const u8*>(why.data()), why.size()});
}

// PlayerList.loadPlayerData: its file - a worker reads it, or it is still in memory.
void Hub::begin_read(Joining& j) {
    if (!keeps_players()) {
        j.state = Joining::kRead;
        return;
    }
    j.state = Joining::kReads;
    const u64 id = j.id;
    files_.read(player_path(j.uuid), this, id, &file_read);  // (may answer at once: `j` is not touched after it)
}

// A player's file has been read (on the hub's thread: from Workers::poll, or from Files::read
// itself). Only noted here: whoever calls is in the middle of something.
void Hub::file_read(void* hub, u64 id, std::span<const u8> bytes, bool found) {
    Hub& self = *static_cast<Hub*>(hub);
    for (Joining& j : self.joining_) {
        if (j.id != id) continue;
        j.state = Joining::kRead;
        j.has_file = found;
        j.not_read = !found && self.files_.read_failed();
        j.file.assign(bytes.begin(), bytes.end());
        return;
    }
    // Nobody: gone, or pushed out by a later login, while its file was read.
}

// Those whose files have come are given a seat and sent on their way, in the order they came in.
void Hub::advance_joins() {
    for (usize i = 0; i < joining_.size();) {
        if (joining_[i].state != Joining::kRead || route(joining_[i])) {
            ++i;
            continue;
        }
        joining_.erase(joining_.begin() + static_cast<std::ptrdiff_t>(i));  // (turned away: no seat)
    }
}

// The player is the server's from here: a seat, a row of the roster - and its connection is given
// to its game, which is handed the rest when the reactor says the connection is the game's.
bool Hub::route(Joining& j) {
    // (Its file has been read meanwhile, and who left under its profile waited for: a ban may have come between.)
    if (const Refusal no = refusal(access_, ops_, j.uuid, j.address, wall_ms())) {
        LOG_INFO("%s is turned away: %s", j.name.c_str(), no.text().plain().c_str());
        refuse(j.conn, j.t, no.text());
        return false;
    }
    // Nobody is let in as somebody new whose file is there: with its next save that would be written over.
    if (UNLIKELY(j.not_read)) {
        LOG_ERROR("%s is turned away: what is kept of it is there and cannot be read (above)", j.name.c_str());
        refuse(j.conn, j.t,
               text::Text::literal(
                   "What this server keeps of you cannot be read. Nothing was changed: whoever runs it finds in its log why."));
        return false;
    }
    if (UNLIKELY(j.has_file && player_is_newer(j.file))) {
        LOG_ERROR(
            "%s is turned away: %s was saved by a newer version of the game than %.*s. It is left as it is, for a server of that "
            "version",
            j.name.c_str(), player_path(j.uuid).c_str(), static_cast<int>(proto::gen::kVersionName.size()),
            proto::gen::kVersionName.data());
        refuse(
            j.conn, j.t,
            text::Text::literal("What this server keeps of you was saved by a newer version of the game than the one it runs, " +
                                std::string(proto::gen::kVersionName) +
                                ". Nothing was changed: it is there again with a server of that version."));
        return false;
    }
    // A seat is free: on_join turned away whoever would have made the players and those on their
    // way in more than max-players, but for the operators there are seats beside those for. Should that ever be untrue, it is a
    // full server, not a crash.
    j.seat = seats_.take();
    if (UNLIKELY(j.seat == kNone)) {
        refuse(j.conn, j.t, kFull);
        return false;
    }
    const u32 game = game_of(j);
    roster_[j.seat] = {true, j.uuid, j.name, j.conn, game, j.address};
    j.known_as = shared_.names().joined(j.uuid, j.name);
    online_.store(++online_count_, std::memory_order_relaxed);
    j.state = Joining::kRouting;
    post(j.conn.reactor, {j.conn.slot, j.conn.gen, OutKind::Route, game, nullptr});
    return true;
}

// Whose player it is: the game of the dimension its file says it is in (the file's first field
// behind its version - the rest is handed on unread), and of a newcomer the one the world's spawn
// is in (PlayerList.placeNewPlayer: "the saved dimension, or the respawn data's"). One whose file names a dimension that this
// server leaves out comes where a newcomer does ("loadedPosition.dimension().map(server::getLevel).orElseGet(...)" - the spawn's
// - PrepareSpawnTask.start; where it stands there, Game::begin_at_spawn).
u32 Hub::game_of(const Joining& j) const {
    if (j.has_file)
        if (const u32 d = player_dimension(j.file); d != kNoDimension && is_game(owner_of_dimension(d)))
            return owner_of_dimension(d);
    const u32 game = owner_of_dimension(spawn_.dimension);
    return is_game(game) ? game : kOverworldGame;
}

void Hub::on_routed(ConnId conn) {
    for (usize i = 0; i < joining_.size(); ++i) {
        Joining& j = joining_[i];
        if (!(j.conn == conn) || j.state != Joining::kRouting) continue;
        auto t = std::make_unique<Traveller>();
        t->conn = j.conn;
        t->seat = j.seat;
        t->transport = j.t;
        t->join = std::move(j.blob);
        t->known_as = std::move(j.known_as);
        t->has_file = j.has_file;
        t->file = std::move(j.file);
        t->strays = std::move(j.strays);
        t->closed = j.closed;
        const u32 game = roster_[j.seat].game;
        const std::string_view kicked = j.kick;
        box_.send(game, MailKind::kArrival, {}, std::move(t));
        asks_ = true;
        joining_.erase(joining_.begin() + static_cast<std::ptrdiff_t>(i));
        if (!kicked.empty()) kick(conn, game, kicked);
        return;
    }
}

// A connection of the hub's has closed.
void Hub::on_leave(ConnId conn) {
    for (usize i = 0; i < joining_.size(); ++i) {
        Joining& j = joining_[i];
        if (!(j.conn == conn)) continue;
        if (j.state == Joining::kRouting) {
            // On its way to its game, which owns the slot when it has it: it is told, and lets go of it.
            j.closed = true;
            return;
        }
        joining_.erase(joining_.begin() + static_cast<std::ptrdiff_t>(i));  // gone before it was a player: it never was one
        break;
    }
    post(conn.reactor, {conn.slot, conn.gen, OutKind::Release, 0, nullptr});  // the slot is the hub's to give back
}

// A game says a player of its is gone (PlayerList.remove): what is kept of it is written, its seat
// is free, and whoever waited for its profile goes on with what it left.
void Hub::on_left(const Left& left, std::unique_ptr<Parcel>& bytes) {
    if (left.seat >= roster_.size() || !roster_[left.seat].here || !(roster_[left.seat].conn == left.conn)) return;
    Online& o = roster_[left.seat];
    const Uuid uuid = o.uuid;
    if (bytes && keeps_players()) files_.write(player_path(uuid), static_cast<Bytes&>(*bytes).data);
    if (o.arrived) {  // the other games have its row: it is gone from the tab list of their players too
        RosterWord gone{};
        gone.what = RosterWord::kGone;
        gone.seat = left.seat;
        gone.dimension = static_cast<u8>(dimension_of(o.game));
        gone.uuid_hi = uuid.hi, gone.uuid_lo = uuid.lo;
        pass_on(o.game, MailKind::kRoster, {reinterpret_cast<const u8*>(&gone), sizeof gone});
    }
    names_changed_ |= o.arrived;
    o = {};
    seats_.give(left.seat);
    online_.store(--online_count_, std::memory_order_relaxed);
    for (Joining& j : joining_)
        if (j.state == Joining::kWaits && j.uuid == uuid) begin_read(j);
}

// A game has sent a player of its on to another dimension (server/travel.cpp): the connection is that
// dimension's game's already (OutKind::Route, which the game posted itself), and the traveller comes
// through here because the roster is the hub's - it says from now on that the player is there, so
// that a kick, and later whatever is for one player, is addressed to the game that has it. The games
// that neither had it nor get it hear that it moved (no client is told: the tab list is the
// server's); the game it goes to is handed the traveller, behind every word the hub passed on before -
// the player's row among them, which is why a game never has to wait for the tab-list entry of
// somebody who arrives.
void Hub::on_travel(u32 from, const Travel& travel, std::unique_ptr<Parcel>& parcel) {
    const Traveller& t = static_cast<const Traveller&>(*parcel);
    const u32 to = travel.to;
    Online* o = t.seat < roster_.size() ? &roster_[t.seat] : nullptr;
    if (!is_game(to) || to == from || !o || !o->here || !(o->conn == t.conn) || o->game != from) {
        // (A game sends on only a player of its own, to a game there is: this is a bug, and the connection
        // is nobody's from here on - it stays open until its client gives up.)
        LOG_ERROR("a traveller from %u to %u that the roster does not know: dropped", from, to);
        return;
    }
    o->game = to;
    if (o->arrived) {
        RosterWord moved{};
        moved.what = RosterWord::kMoved;
        moved.mode = o->mode;
        moved.dimension = static_cast<u8>(dimension_of(to));
        moved.seat = t.seat;
        moved.uuid_hi = o->uuid.hi, moved.uuid_lo = o->uuid.lo;
        for (const u32 game : games_)
            if (game != from && game != to && !loops_[game].stopped) box_.send_as(game, MailKind::kRoster, moved);
    }
    const u32 seat = t.seat;
    // ---- what everyone heard meanwhile. The player hears what the server is told from the game that has it:
    // the one it left, as long as it was there; the one it goes to, from the record behind its arrival on
    // (Game::read_mail owes it what it reads before it has made the player). What lies between, it would hear
    // from neither:
    //   - what the game it goes to has said and the hub has not read yet - that game told its own players, and
    //     the game the player left will read it when the player is long gone. The hub says how many of that
    //     game's records it has read; the game says the rest to the player as it arrives;
    //   - what the hub passed on to the game the player left and that game had not read when the player went,
    //     and what that game said itself after it: said here to the player alone, behind its arrival.
    static_cast<Traveller&>(*parcel).hub_read = counts_[to].read;
    box_.send(to, MailKind::kArrival, {}, std::move(parcel));
    said_.each(said_count_ - SaidLog<Said>::kMost, said_count_, [&](const Said& e, u32) {
        const bool missed = e.origin == from ? static_cast<i32>(e.from_index - travel.said) > 0
                                             : (e.sent >> from & 1) && static_cast<i32>(e.index_for(from) - travel.heard) > 0;
        if (missed) say_to(seat, e.kind, e.record());
    });
}

// A record of what everyone hears, for one player: to the game that has it.
void Hub::say_to(u32 seat, MailKind kind, std::span<const u8> bytes) {
    const Online& o = roster_[seat];
    box_.send_as(o.game, MailKind::kFor, For{seat, o.conn, static_cast<u32>(kind)}, bytes);
}

// A game was handed a record for a player it does not have: it sent it on. As a kick that comes back.
void Hub::on_for_returned(u32 from, std::span<const u8> record) {
    For f;
    if (record.size() < sizeof f) return;
    std::memcpy(&f, record.data(), sizeof f);
    if (f.seat >= roster_.size()) return;
    const Online& o = roster_[f.seat];
    if (o.here && o.conn == f.conn && o.game != from) box_.send(o.game, MailKind::kFor, record);
}

// A game was told to put a player out and does not have it: it sent it on. The roster says who has
// it now - the traveller was mailed before this, so the hub has read of that - and that game is told
// the same. (Nobody: it has left the server meanwhile, which is all the kick was for.)
void Hub::on_kick_returned(std::span<const u8> record) {
    Kick k;
    if (record.size() < sizeof k) return;
    std::memcpy(&k, record.data(), sizeof k);
    for (const Online& o : roster_) {
        if (!o.here || !(o.conn == k.conn)) continue;
        // (That may be the game that sent it on: the player has been elsewhere and back since. Its traveller is in the mail ahead
        // of this - and had it left the server, that game would have said so ahead of what it sent on.)
        box_.send(o.game, MailKind::kKick, record);
        return;
    }
}

// ---------------------------------------------------------------------------- what everyone hears

// What one game told the whole server, to every other game. A game that has stopped reads nothing
// more; one that stands is not kept a backlog of what was said meanwhile - its players' clients
// time out - but of what it must know when it ticks again: the roster.
// What a game told its players and everyone else is to be told - a packet, a chat message - or changed of
// what the server is set to (`to_all`: the game that said it hears it too, and a game that stands is kept it):
// passed on, counted, and kept for a while, for whoever was between two games when it was said (on_travel).
void Hub::say(u32 from, MailKind kind, std::span<const u8> bytes, bool to_all) {
    Said e;
    e.origin = from;
    e.kind = kind;
    e.from_index = ++counts_[from].read;
    e.length = bytes.size();
    e.bytes.reserve(bytes.size() + counts_.size() * sizeof(u32));
    e.bytes.assign(bytes.begin(), bytes.end());
    e.bytes.resize(bytes.size() + counts_.size() * sizeof(u32));
    for (const u32 game : games_) {
        const Loop& l = loops_[game];
        if (!to_all && (game == from || l.stopped || l.stands)) continue;
        e.sent |= 1u << game;
        const u32 index = ++counts_[game].sent;
        std::memcpy(e.bytes.data() + e.length + game * sizeof index, &index, sizeof index);
        box_.send(game, kind, bytes);
    }
    said_.put(++said_count_, std::move(e));
}

void Hub::pass_on(u32 from, MailKind kind, std::span<const u8> bytes) {
    for (const u32 game : games_) {
        const Loop& l = loops_[game];
        if (game == from || l.stopped || (l.stands && kind != MailKind::kRoster)) continue;
        box_.send(game, kind, bytes);
    }
}

// A game reports of a player of its (PlayerList.placeNewPlayer's tab-list entry, a changed game
// mode, a latency): the roster is brought up to date, and the other games are told the row.
void Hub::on_roster(u32 from, std::span<const u8> record) {
    RosterWord w;
    if (record.size() < sizeof w) return;
    std::memcpy(&w, record.data(), sizeof w);
    if (w.seat >= roster_.size()) return;
    Online& o = roster_[w.seat];
    // (Of one that is gone, or whose seat is another's by now: nothing.)
    // (...or of one this game has sent on: the game that has it says what there is to say.)
    if (!o.here || o.game != from || !(o.uuid == Uuid{w.uuid_hi, w.uuid_lo})) return;
    switch (w.what) {
        case RosterWord::kArrived:
            o.arrived = true;
            o.mode = w.mode;
            o.latency_ms = w.latency_ms;
            o.listed_ns = w.listed_ns;
            names_changed_ = true;
            break;
        case RosterWord::kMode: o.mode = w.mode; break;
        case RosterWord::kLatency: o.latency_ms = w.latency_ms; break;
        case RosterWord::kListed:
            o.listed_ns = w.listed_ns;
            names_changed_ = true;
            break;
        case RosterWord::kChatSession: break;  // (the games' to know: the hub tells no client of anybody's session)
        default: return;  // (that one is gone, or in another dimension, is the hub's to say: on_left, on_travel)
    }
    if (!o.arrived) return;
    w.dimension = static_cast<u8>(dimension_of(from));
    std::vector<u8> word(record.begin(), record.end());
    std::memcpy(word.data(), &w, sizeof w);
    pass_on(from, MailKind::kRoster, word);
}

// ---------------------------------------------------------------------------- settings, world.json

// A game changed a setting (it has it already). What the hub keeps of it is brought up to date, and
// every game is told - the one that said it too, which is how it knows that the hub has heard it.
void Hub::on_set(u32 from, std::span<const u8> record) {
    SetHeader h;
    if (record.size() < sizeof h) return;
    std::memcpy(&h, record.data(), sizeof h);
    const std::span<const u8> value = record.subspan(sizeof h);
    switch (h.setting) {
        case Setting::kWorldSpawn:
            // (world.json has it when the game next hands over what it keeps there, as level.dat has.)
            if (value.size() == sizeof spawn_) std::memcpy(&spawn_, value.data(), sizeof spawn_);
            break;
        case Setting::kSpawnMoved: break;  // (the games' to know)
        case Setting::kOperator: {
            OpValue v;
            if (value.size() < sizeof v) break;
            std::memcpy(&v, value.data(), sizeof v);
            const Uuid uuid{h.key_hi, h.key_lo};
            std::erase_if(ops_, [&](const Op& op) { return op.uuid == uuid; });
            if (v.op)
                ops_.push_back({uuid,
                                std::string(reinterpret_cast<const char*>(value.data()) + sizeof v, value.size() - sizeof v),
                                v.level, v.bypasses_player_limit != 0});
            else
                put_out_unlisted_ = true;  // (DeOpCommands: "source.getServer().kickUnlistedPlayers()")
            write_ |= kOpsFile;
            break;
        }
        case Setting::kBanned:
        case Setting::kBannedIp:
        case Setting::kWhitelisted:
        case Setting::kUseWhitelist: on_access(h, value); break;
        case Setting::kReloadWhitelist: break;  // (below: behind the word of it)
        case Setting::kWhitelist: return;       // (the hub's own word, and no game's)
        case Setting::kPace: {
            Pace pace;
            if (value.size() != sizeof pace) break;
            std::memcpy(&pace, value.data(), sizeof pace);
            sprinting_ = pace.scheduled_sprint_ticks > 0;
            conducting_ = s_.tick_on_ping || pace.frozen || sprinting_;
            break;
        }
        default:  // a number: the games have it, and the hub keeps the game rules among them for world.json
            if (const u32 rule = game_rule_of(h.setting); rule != kGameRuleCount) {
                i64 number;
                if (value.size() != sizeof number) break;
                std::memcpy(&number, value.data(), sizeof number);
                kept_.rules.set(rule, static_cast<i32>(number));
            }
            break;
    }
    h.from = static_cast<u8>(from);
    std::vector<u8> word(record.begin(), record.end());
    std::memcpy(word.data(), &h, sizeof h);
    say(from, MailKind::kSet, word, true);
    // The list that a game reads behind this word was read after it was asked for: until then nobody is put out by the old one
    // (Game::whitelist_is_old_).
    if (h.setting == Setting::kReloadWhitelist) reload_whitelist();
}

// ---------------------------------------------------------------------------- who may come in

// A game changed one of the lists of who may come in, or whether the whitelist is asked. It has put out who is in it and is not
// to be here any more; whoever else that is of, wherever it is by now, is put out by the roster. (Of its own players it is told
// again: one may have been in the mail to it. Who is gone is nobody's.)
void Hub::on_access(const SetHeader& h, std::span<const u8> value) {
    const Uuid key{h.key_hi, h.key_lo};
    access_.apply(h.setting, key, value);
    if (h.setting == Setting::kWhitelisted && reloading_) since_reload_.push_back({key, {value.begin(), value.end()}});
    switch (h.setting) {
        case Setting::kBanned:
        case Setting::kBannedIp: {
            const bool address = h.setting == Setting::kBannedIp;
            write_ |= address ? kIpBansFile : kBansFile;
            const UserList<Ban>& list = address ? access_.ip_bans : access_.bans;
            if (!list.find(key)) break;  // (a pardon)
            for (const Online& o : roster_)
                if (o.here && (address ? o.address : o.uuid) == key)
                    kick(o.conn, o.game, address ? kAddressBannedNow : kBannedNow);
            break;
        }
        case Setting::kWhitelisted:
            write_ |= kWhitelistFile;
            put_out_unlisted_ |= !access_.whitelist.find(key);  // (removePlayers; addPlayers asks nobody to go)
            break;
        default:  // kUseWhitelist
            write_ |= kDoorFile;
            put_out_unlisted_ |= access_.use_whitelist;  // enableWhitelist
            break;
    }
}

// PlayerList.reloadWhiteList, by a worker. What is changed until the file is here is changed in the list there is, and in what
// was read: vanilla reads it before the next line runs.
void Hub::reload_whitelist() {
    if (reloading_) {
        reload_again_ = true;
        return;
    }
    if (write_ & kWhitelistFile) write_lists();  // (what is not written yet is answered from memory: Files::read)
    reloading_ = true;
    since_reload_.clear();
    files_.read(access_files_.whitelist, this, 0, &whitelist_read);  // (may answer at once)
}

void Hub::whitelist_read(void* hub, u64, std::span<const u8> bytes, bool found) {
    Hub& self = *static_cast<Hub*>(hub);
    if (self.reload_again_) {  // (it was asked for once more meanwhile, and the file may be another since)
        self.reload_again_ = false;
        self.files_.read(self.access_files_.whitelist, hub, 0, &whitelist_read);
        return;
    }
    self.reloading_ = false;
    if (found) {  // "if (!this.file.exists()) return": the list stays what it is
        self.access_.whitelist.clear();
        std::string err;
        // A file that is none leaves a list of what stood before the mistake, as in vanilla: nobody is let in by a mistake.
        std::erase(self.access_.unreadable, self.access_files_.whitelist);
        if (!parse_whitelist({reinterpret_cast<const char*>(bytes.data()), bytes.size()}, self.access_.whitelist, err)) {
            LOG_ERROR("%s cannot be read: %s", self.access_files_.whitelist.c_str(), err.c_str());
            self.access_.unreadable.push_back(self.access_files_.whitelist);
        }
        for (const auto& [key, value] : self.since_reload_) self.access_.apply(Setting::kWhitelisted, key, value);
        if (!self.since_reload_.empty()) self.write_ |= kWhitelistFile;
        self.publish_ = true;
    }
    // (Said where there is no file too: the games wait for it.)
    SetHeader h{};
    h.setting = Setting::kWhitelist;
    self.say(kHub, MailKind::kSet, word_with(h, whitelist_word(self.access_.whitelist)), true);
    self.since_reload_.clear();
    self.put_out_unlisted_ = true;
}

// Once a pass, whatever was changed in it: who is not to be here is put out, the files are written - by a worker - and the door
// has the lists as they are now.
void Hub::keep_access(u64 now) {
    // (Not by a list that is being read again: whitelist_read says when. Vanilla has read it before the next line runs.)
    if (UNLIKELY(put_out_unlisted_) && !reloading_) {
        put_out_unlisted_ = false;
        // kickUnlistedPlayers: who is on the list stays. (Not who is an operator: that lets in, and does not keep.)
        if (access_.enforce_whitelist && access_.use_whitelist)
            for (const Online& o : roster_)
                if (o.here && !access_.whitelist.find(o.uuid)) kick(o.conn, o.game, kNotListed);
    }
    // (The door ahead of the files: who reads in one that somebody is banned finds the door shut.)
    if (UNLIKELY(publish_ || write_ != 0)) {
        publish_ = false;
        shared_.door().set(std::make_shared<const Door::Snapshot>(Door::Snapshot{access_, ops_}));
    }
    if (UNLIKELY(write_ != 0)) write_lists();
    // usercache.json, once a second at the most: five hundred who join at once are one file.
    if (names_written_ns_ == 0 || now - names_written_ns_ > 1'000'000'000ull) {
        std::string json;
        if (shared_.names().take_unsaved(json)) {
            names_written_ns_ = now;
            write_list(access_files_.names, json);
        }
    }
}

void Hub::write_lists() {
    // (While the whitelist is being read what is on the disk is somebody's who has just written it: whitelist_read writes it.)
    const u32 which = write_ & ~(reloading_ ? u32{kWhitelistFile} : 0);
    write_ &= ~which;
    if (which & kOpsFile) write_list(s_.ops_file, ops_json(ops_));
    if (which & kBansFile) write_list(access_files_.bans, bans_json(access_.bans, false, wall_ms()));
    if (which & kIpBansFile) write_list(access_files_.ip_bans, bans_json(access_.ip_bans, true, wall_ms()));
    if (which & kWhitelistFile) write_list(access_files_.whitelist, whitelist_json(access_.whitelist));
    if (which & kDoorFile) write_list(access_files_.door, door_json(access_.use_whitelist, s_.white_list));
}

void Hub::write_list(const std::string& path, const std::string& json) {
    if (json.empty()) return;  // (the log says why: what is there is better than nothing)
    // One that could not be read is somebody's, with a mistake in it: it is put aside, not written over.
    if (const auto at = std::find(access_.unreadable.begin(), access_.unreadable.end(), path); at != access_.unreadable.end()) {
        access_.unreadable.erase(at);
        if (base::replace_file(path.c_str(), (path + ".unreadable").c_str()))
            LOG_WARN("%s could not be read, and is now %s.unreadable", path.c_str(), path.c_str());
    }
    files_.write(path, {reinterpret_cast<const u8*>(json.data()), json.size()});
}

// A game changed one of the bars of /bossbar: the hub's copy is what world.json is written from (on_world), and every game is
// told, the one that said it too - as of a setting. But it is none of what is counted and kept for who is on its way (say):
// what a player's client has of the bars goes along with it, and where it arrives it is told what is otherwise
// (Game::follow_bars).
void Hub::on_bar(u32 from, std::span<const u8> record) {
    SetHeader h;
    if (record.size() < sizeof h) return;
    std::memcpy(&h, record.data(), sizeof h);
    kept_.bars.apply(h.setting, {h.key_hi, h.key_lo}, record.subspan(sizeof h));
    h.from = static_cast<u8>(from);
    std::vector<u8> word(record.begin(), record.end());
    std::memcpy(word.data(), &h, sizeof h);
    for (const u32 game : games_)
        if (!loops_[game].stopped) box_.send(game, MailKind::kBar, word);
}

// A game hands over what world.json keeps of it: its count of ticks, the clocks it owns, its world border, and - of
// the one that advances it (weather_owner) - the weather, and of the one it comes to when a trader does.
void Hub::on_world(const WorldState& state) {
    if (state.dimension >= dimension_count()) return;
    kept_.set_game_time(state.dimension, state.game_time);
    for (u32 clock = 0; clock < clock_count(); ++clock)
        if (clock_owner(clock, DimensionSet::of_owners(box_.there())) == state.dimension)
            kept_.time.clocks[clock] = state.clocks[clock];
    if (weather_owner(DimensionSet::of_owners(box_.there())) == state.dimension) kept_.time.weather = state.weather;
    kept_.of(state.dimension).border = state.border;
    kept_.of(state.dimension).forced = state.forced;
    if (state.dimension == kOverworldDimension) kept_.trader = state.trader;
    write_world();
    // The scoreboard is one for all of them, and to write it is to hold it - tens of milliseconds of a hundred thousand scores,
    // while no game writes one: once an autosave, then; and behind each that stops, whose last counts are in it.
    if (state.dimension == kOverworldDimension || stopping_) write_scoreboard(), write_storages();
}

// world.json: what the world was opened with, the spawn it has now, what each game last handed
// over, and what is the server's own (server/shared.hpp) as it is now - through a worker, as every file.
void Hub::write_world() {
    if (info_.dir.empty() || !info_.writes) return;
    shared_.copy_to(kept_);
    kept_.packs = packs_.config();
    const bool elsewhere = info_.spawn_elsewhere.has && (!spawn_.has || spawn_.stands_in);
    const std::string json = world_json(info_, elsewhere ? info_.spawn_elsewhere : spawn_, kept_);
    if (UNLIKELY(json.empty())) {  // (a string in it that is no text: the file that is there is better than none)
        LOG_ERROR("%s/world.json could not be written: it is what it was", info_.dir.c_str());
        return;
    }
    files_.write(info_.dir + "/world.json", {reinterpret_cast<const u8*>(json.data()), json.size()});
}

// scoreboard.bin, where anything of it is another than it was when it was last written (server/records/scoreboard_file.cpp) - or
// where that did not come to the disk.
void Hub::write_scoreboard() {
    if (info_.dir.empty() || !info_.writes) return;
    const std::string path = scoreboard_file(info_.dir);
    if (UNLIKELY(files_.failed(path))) shared_.scoreboard().unsaved();
    if (base::ByteBuf board; shared_.scoreboard().save(board)) files_.write(path, {board.data, board.len});
}

// storages.bin, likewise (server/commands/storages.hpp).
void Hub::write_storages() {
    if (info_.dir.empty() || !info_.writes) return;
    const std::string path = storages_file(info_.dir);
    if (UNLIKELY(files_.failed(path))) shared_.storages().unsaved();
    if (base::ByteBuf all; shared_.storages().save(all)) files_.write(path, {all.data, all.len});
}

u32 Hub::playing() const {
    u32 out = 0;
    for (const u32 game : games_)
        if (!loops_[game].stopped && !loops_[game].quiet) out |= 1u << game;
    return out;
}

// `/save-all` was typed in a game: every one is asked for its part. Or one of them has done it.
void Hub::on_save(u32 from, MailKind kind, std::span<const u8> bytes) {
    SaveWord word;
    if (bytes.size() != sizeof word) return;
    std::memcpy(&word, bytes.data(), sizeof word);
    if (kind == MailKind::kSaveAll) {
        word.from = static_cast<u8>(from);
        const Saving saving{word, playing(), files_.failures(), false, 0};
        for (u32 left = saving.waits_for; left != 0; left &= left - 1)
            box_.send_as(static_cast<u32>(std::countr_zero(left)), MailKind::kSaveAll, word);
        if (word.flush) files_.sync_all(true);
        files_.retry();  // (what could not be written before)
        savings_.push_back(saving);
        return;
    }
    for (Saving& s : savings_)
        if (s.word.id == word.id && s.word.from == word.from) {
            s.waits_for &= ~(1u << from);
            s.word.ok &= word.ok;
        }
}

// What every game has handed over is on its way into the hub's files, or in them: who asked hears of it - with `flush` when
// what was handed over is on the disk. What went wrong is said at once, and the rest of it is not waited for. A game that stands
// does not answer, and is not waited for either: what is its own was not saved.
void Hub::tend_savings() {
    const u32 there = playing();
    std::erase_if(savings_, [&](Saving& s) {
        for (u32 left = s.waits_for; left != 0; left &= left - 1) {
            const u32 game = static_cast<u32>(std::countr_zero(left));
            if ((there >> game & 1) && !loops_[game].stands) continue;
            s.waits_for &= ~(1u << game);
            s.word.ok &= static_cast<u8>(!loops_[game].stands);
        }
        if (s.word.flush && files_.failures() != s.failures) s.word.ok = 0;
        if (s.word.ok) {
            if (s.waits_for != 0) return false;
            if (!s.handed) s.handed = true, s.files = files_.written();
            if (s.word.flush && !files_.settled(s.files)) return false;
        }
        box_.send_as(s.word.from, MailKind::kSavedAll, s.word);
        return true;
    });
    if (savings_.empty()) files_.sync_all(false);
}

// ---------------------------------------------------------------------------- conducting

// The games that wait are told to begin. A game that paces itself never waits. One that is
// frozen or sprinting does, after every loop, and says when its next is due: then every game is
// begun together, when all have ended and the latest of them is due - a frozen server is one
// sequence of loops (docs/conventions/dimensions.md, "Time"). A game that waits while the server is
// not conducted - it has not heard yet that the game runs again - is begun by itself, when it is due.
// Of a server that nobody is on a loop is begun only for what there is to do in one: a line of the console, a chunk to be
// written.
void Hub::conduct(u64 now) {
    next_begin_ = 0;
    const bool together = (conducting_ || paused_) && !stopping_;  // (a server that stops leads nobody: each game ends by itself)
    bool all = true, any = false;
    u64 latest = 0;
    for (const u32 game : games_) {
        const Loop& l = loops_[game];
        if (l.stopped) continue;
        all &= l.waiting;
        any |= l.waiting;
        latest = std::max(latest, l.due_ns);
    }
    if (!any) return;
    if (UNLIKELY(s_.tick_on_ping)) latest = when_asked(latest, now);
    const auto due = [&](u64 at) {
        if (stop_sent_ || at <= now) return true;  // (a game that waits is to read that the server stops: at once)
        next_begin_ = next_begin_ ? std::min(next_begin_, at) : at;
        return false;
    };
    if (together) {
        if (!all || sleeps() || !due(latest))
            return;  // the others are still in their loops, or nobody needs one, or it is not due
        if (UNLIKELY(s_.tick_on_ping)) asked_ = box_.asked_ticks().count(), pinged_ns_ = 0, ++begun_for_[why_];
        ++loop_;
        for (const u32 game : games_) {
            if (!loops_[game].waiting) continue;
            loops_[game].waiting = false;
            box_.begin(game, loop_);
        }
        box_.set_loop(loop_);  // (what is mailed from here on is this loop's: the next reads it)
        // (What found no room in a ring is read by none of them in this loop: it is something for the next.)
        sent_at_loop_ = box_.sent() - static_cast<u32>(box_.waiting());
        stirred_ns_ = now;
        return;
    }
    for (const u32 game : games_) {
        Loop& l = loops_[game];
        if (!l.waiting || !due(l.due_ns)) continue;
        l.waiting = false;
        box_.begin(game, ++loop_);
        box_.set_loop(loop_);
    }
}

// A test lets the time go (Settings::tick_on_ping): the loop that is due at `due_ns` by the clock begins when it is asked for
// (server/asked_ticks.hpp), and waits for that. What is asked for is a tick in which all has come that was on its way: while a
// worker has anything in hand, or a line of the console is not here yet, a loop begins twenty times a second at the most - a
// client that waits for a chunk would see sixty go by where it sees two. Whoever has asked is to find the server where they left
// it, though the machine is busy with other things and they get no turn for a while; who has not asked for longer than that - or
// never does, or plays no more - has the clock.
u64 Hub::when_asked(u64 due_ns, u64 now) {
    constexpr u64 kWorkNs = 40 * base::kNsPerMs, kUnsaidNs = 100 * base::kNsPerMs, kPatienceNs = 400 * base::kNsPerMs;
    why_ = kNobody;
    if (due_ns == 0 || online_.load(std::memory_order_relaxed) == 0) return due_ns;
    const AskedTicks::Count asked = box_.asked_ticks().count();
    const bool pinged = asked.pings != asked_.pings, time = asked.time != asked_.time;
    if (pinged && !pinged_ns_) pinged_ns_ = now;
    if (pinged || time) asked_ns_ = now;
    if (!io_.all_at_rest() || (console_ && !console_->at_rest())) return why_ = kAtWork, due_ns + kWorkNs;
    if (time) return why_ = kTime, now;
    if (!pinged) return std::max(due_ns, asked_ns_ + kPatienceNs);  // (a word that comes behind its tick is none)
    if (asked.words != asked_.words) return why_ = kAWord, now;
    return why_ = kNoWord, pinged_ns_ + kUnsaidNs;
}

// ---------------------------------------------------------------------------- a server that nobody is on

// MinecraftServer.tickServer: "if (playerList.getPlayerCount() == 0 && !tickRateManager.isSprinting()) emptyTicks++; else
// emptyTicks = 0; if (emptyTicks >= emptyTickThreshold) { if (emptyTicks == emptyTickThreshold) { LOGGER.info("Server empty for
// {} seconds, pausing"); autoSave(); } tickConnection(); return; }". Vanilla counts ticks, twenty for a second whatever the tick
// rate is; here it is the time that has passed, as wherever a setting has seconds. And vanilla goes on with its loop, in which it
// sees to its connections and its console and to nothing else: here those are the reactors' and the hub's, which wait to be
// woken, and no game loops at all but for what one of them has for it (conduct). A game that is frozen is paused as well.
void Hub::watch_empty(u64 now) {
    if (s_.pause_when_empty_seconds <= 0 || !started_ || stopping_) return;
    if (online_count_ != 0 || sprinting_) {
        empty_since_ns_ = 0;
        if (UNLIKELY(paused_)) pause(false, now);
        return;
    }
    if (paused_) return;
    if (empty_since_ns_ == 0) empty_since_ns_ = now;
    if (now - empty_since_ns_ < static_cast<u64>(s_.pause_when_empty_seconds) * base::kNsPerSec) return;
    LOG_INFO("Server empty for %d seconds, pausing", s_.pause_when_empty_seconds);
    pause(true, now);
}

void Hub::pause(bool on, u64 now) {
    paused_ = on;
    stirred_ns_ = now;
    for (const u32 game : games_) {
        if (!loops_[game].stopped) box_.send_as(game, MailKind::kPause, static_cast<u8>(on));
        loops_[game].moved_ns = now;  // (it stood because it was let: watch_loops)
    }
}

// Every game waits, none needs a loop, and there is nothing for one that it has not had one for.
bool Hub::sleeps() const {
    if (!paused_ || stopping_ || box_.sent() != sent_at_loop_ || !box_.settled()) return false;
    for (const u32 game : games_)
        if (!loops_[game].stopped && (!loops_[game].waiting || loops_[game].busy)) return false;
    return true;
}

// ---------------------------------------------------------------------------- the console, stopping

// DedicatedServer.handleConsoleInputs: what was typed on stdin runs in the overworld's game. The
// lines the console's thread handed over together are mailed together: one loop of the game
// reads them all, never the first by one loop and the second by the next.
void Hub::read_console() {
    std::string line;
    while (console_ && console_->next(line)) {
        box_.send(kOverworldGame, MailKind::kConsole, {reinterpret_cast<const u8*>(line.data()), line.size()});
        asks_ = true;
    }
    // DedicatedServer.runCommand: "this.executeBlocking(...)", on the thread that has the overworld.
    cmd::ConsoleLine remote;
    while (remote_ && remote_->next(remote)) {
        box_.send(kOverworldGame, MailKind::kConsole, {reinterpret_cast<const u8*>(remote.line.data()), remote.line.size()},
                  std::make_unique<cmd::Listening>(std::move(remote.listener)));
        asks_ = true;
    }
}

// Who is online, for whoever asks by the query (MinecraftServer.getPlayerNames: PlayerList.players, in its order). Once a pass at
// the most, and only while somebody could ask.
void Hub::tell_names() {
    names_changed_ = false;
    if (!remote_ || !remote_->tells_names()) return;
    std::vector<const Online*> online;
    for (const Online& o : roster_)
        if (o.here && o.arrived) online.push_back(&o);
    std::stable_sort(online.begin(), online.end(), [](const Online* a, const Online* b) { return a->listed_ns < b->listed_ns; });
    std::vector<std::string> names;
    names.reserve(online.size());
    for (const Online* o : online) names.push_back(o->name);
    remote_->set_names(std::move(names));
}

// Every game begins its first loop when all have opened their worlds: they count their ticks, and
// run every clock, from the same moment. (A server that is to stop before that begins them all the
// same: each reads that it stops.)
void Hub::start_games() {
    if (!stop_sent_)
        for (const u32 game : games_)
            if (!loops_[game].ready) return;
    started_ = true;
    ++loop_;
    for (const u32 game : games_) box_.begin(game, loop_);
    box_.set_loop(loop_);
}

// What a worker has read of the data packs is handed to the games, and the next that was asked for is begun.
void Hub::tend_packs() {
    u32 there = 0;
    for (const u32 game : games_)
        if (!loops_[game].stopped) there |= 1u << game;
    packs_.tend(there);
}

// A game that has not looped for ten seconds stands: the log says so, once - and again when it
// ticks on. (Its players' clients time out; nobody else is held up: docs/conventions/dimensions.md,
// "Stopping, and a game that stands".)
void Hub::watch_loops(u64 now) {
    if (stop_sent_) return;  // (a game that saves its world has left its loop)
    for (const u32 game : games_) {
        Loop& l = loops_[game];
        const u32 loops = box_.loops_of(game);
        if (l.stopped || loops == 0) continue;  // (it has not begun: it opens its world)
        const std::string_view name = kDimensions[dimension_of(game)].name;
        // (One that stands for another one's run hangs in nothing, and hears what is said meanwhile: the one whose run it is
        // does.)
        if (loops != l.loops || l.moved_ns == 0 || (paused_ && l.waiting) || box_.stands_for_another(game)) {
            if (l.stands) LOG_INFO("%.*s ticks again", static_cast<int>(name.size()), name.data());
            l.loops = loops;
            l.moved_ns = now;
            l.stands = false;
        } else if (!l.stands && now - l.moved_ns > kStandsNs) {
            l.stands = true;
            LOG_WARN("%.*s has not ticked for %llu seconds: its players are held up, the other dimensions go on",
                     static_cast<int>(name.size()), name.data(), static_cast<unsigned long long>(kStandsNs / 1'000'000'000ull));
        }
    }
}

// The server stops: a signal, or `/stop` in a game. Nobody joins from here on; whoever was on its
// way in and is not a game's yet is turned away.
void Hub::begin_stop() {
    if (stopping_) return;
    stopping_ = true;
    shared_.stop();
    packs_.stop();
    for (usize i = 0; i < joining_.size();) {
        Joining& j = joining_[i];
        if (j.state == Joining::kRouting) {
            ++i;
            continue;
        }
        refuse(j.conn, j.t, kStopped);
        joining_.erase(joining_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

}  // namespace server
