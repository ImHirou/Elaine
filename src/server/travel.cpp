// SPDX-License-Identifier: GPL-3.0-or-later
// A player goes from one dimension to another - docs/conventions/dimensions.md, "A connection has one
// owner at a time", "What crosses: a traveller", "Arriving". The one place where a player leaves a
// game that is not leaving the server, and the one where such a player arrives.
//
//   mark_leaving     where it is decided - a command, a respawn whose place is elsewhere: the player is out
//                    of this level there and then (take_out: ServerLevel.removePlayerImmediately - whoever saw
//                    it sees it no more, its menus are closed), as it is in vanilla, where the rest of the
//                    command finds it in the other level already. Its row stays until the loop ends, and
//                    what its connection sends behind the mark is kept for where it arrives (keep_for_arrival).
//   leave_marked     where the loop ends, before its flush: what is kept of the player is written as a
//                    file is (server/save/player_data.hpp), the bytes of this loop are posted by
//                    themselves - the last this game writes to the stream - and behind them the Route.
//   finish_departures  behind the flush: the reactor's records are read on until it has said that the
//                    connection is the other game's (InKind::Routed); what the connection sent until then
//                    goes along (strays), what other connections sent is kept for the next loop's drain
//                    (carry_). Then the hub is handed the traveller (MailKind::kTravel), and hands it on.
//   arrive           in the game it goes to, where a join is admitted: the player is made of its file
//                    and of what no file holds (Crossing), and its client is told what vanilla's
//                    ServerPlayer.teleport tells one that changes dimension, in that order - or, of one
//                    that died and comes back, nothing yet: Game::respawn does, when its place is found.
//
// One loop later than vanilla has it there: the first entry of that file's list of differences.
#include <algorithm>
#include <cstring>
#include <thread>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/locator.hpp"
#include "server/packs/packs.hpp"
#include "server/records/criteria.hpp"
#include "server/records/scores.hpp"
#include "server/records/tracks.hpp"

namespace server {

using namespace proto;
using net::InHeader;
using net::InKind;
using net::OutKind;

namespace {

// A game that has not begun a loop for this long takes nobody: "A game does not send a traveller to a
// game that stands". (The hub's own patience with one is twice this - Hub::kStandsNs - and only speaks.)
constexpr u64 kStandsMs = 5000;
// How long a game that paces itself reads on for a Routed at a loop's end before it lets the next
// loop find it; a conducted game - and one that stops - waits it out (kPatientNs: then something is broken).
constexpr u64 kRoutedWaitNs = 250'000;
constexpr u64 kPatientNs = 5 * base::kNsPerSec;

}  // namespace

void bound_strays(std::span<const std::unique_ptr<Traveller>> arrivals, usize most) {
    usize kept = 0;
    for (const auto& t : arrivals) {
        const usize n = t->strays.bytes.size();
        if (LIKELY(!t->waits || n <= Strays::kMaxBytes)) continue;
        if (kept + n > most)
            t->strays.refuse();
        else
            kept += n;
    }
}

// ---------------------------------------------------------------------------- which games tick

// Every game counts its loops where any thread may read the count (Mail::Box::looped). This game
// looks at the others' once a loop and remembers when each last moved. (Of a server that was paused none did, for as long as that
// was: that is no game that stands.)
void Game::watch_games() {
    // (Nor does one that this game has not seen loop while it stood still for the other's line, or the other for one of its own.)
    const u64 stood_ms = floor_.stood() / base::kNsPerMs;
    for (const u32 dimension : there_) {
        Seen& seen = seen_[owner_of_dimension(dimension)];
        const u32 loops = box_.loops_of(owner_of_dimension(dimension));
        if (loops != seen.loops || seen.moved_ms == 0 || UNLIKELY(paused_))
            seen = {loops, tick_ms_};
        else
            seen.moved_ms += stood_ms;
    }
}

// ...or there is none: nobody goes to a dimension that the server leaves out, and nothing is asked of it.
bool Game::game_stands(u32 dimension) {
    return !there_.has(dimension) || tick_ms_ - seen_[owner_of_dimension(dimension)].moved_ms > kStandsMs;
}

// ---------------------------------------------------------------------------- leaving

bool Game::mark_leaving(u32 pi, u32 dimension, const Arrival& arrival) {
    if (dirty_[pi] & kLeaving) return false;
    if (dimension == dimension_ || dimension >= kDimensionCount || game_stands(dimension)) return false;
    // ServerPlayer.teleport: "if (!transition.asPassenger()) removeVehicle()" (of one that goes with what it rides,
    // riders_cross has done more than that, and who died sits on nothing).
    remove_vehicle(pi);
    Departure& d = departures_.emplace_back();
    d.who = ents_.handle(pi);
    d.to = owner_of_dimension(dimension);
    d.arrival = arrival;
    if (UNLIKELY(!shown_bars_.empty())) {
        leave_bars(pi);
        bars_seen(pi, d.bars);
    }
    dirty_[pi] |= kLeaving;
    take_out(pi, d);
    // ServerPlayer.teleport ends with "this.teleportSpectators(transition, oldLevel)" - not PlayerList.respawn.
    if (!arrival.comes_back()) take_spectators(ents_.handle(pi), dimension, arrival);  // (`d` may be elsewhere by now)
    return true;
}

// Entity.teleportSpectators: "for (ServerPlayer player : List.copyOf(oldLevel.players())) if (player.getCamera() ==
// this) { player.teleport(transition); player.setCamera(null); }" - whoever looks through what leaves for another
// dimension goes the same way, to the same place, and has its own eyes again when it is there. A place that the
// game it comes to has to find (a portal's other side) is found for each of them from the same numbers; what a
// transition takes against the traveller's own - how it is turned - a spectator has as its camera has it
// (ServerPlayer.tick: absSnapTo the camera, every tick).
void Game::take_spectators(entity::Handle watched, u32 dimension, const Arrival& arrival) {
    for (u32 q = 0; q < players_.size(); ++q) {
        // (Who looks through a part of a dragon stays: the dragon that arrives has parts of its own.)
        if (players_[q].camera != watched || players_[q].camera_part || (dirty_[q] & kLeaving) ||
            (ents_.flags[q] & entity::flag::kGone))
            continue;
        Arrival follows = arrival;
        follows.pearl = follows.mite = follows.has_camera = follows.rides = follows.carries = false;
        follows.beside = arrival.beside || arrival.rides;  // (`seat` says how far behind: that of the one it looked through)
        follows.own_eyes = true;
        drop_camera(q);  // (said where it arrives: vanilla's setCamera(null) comes behind the teleport)
        mark_leaving(q, dimension, follows);
    }
}

// What it looked through is let go of, and its client is not told here.
void Game::drop_camera(u32 pi) {
    players_[pi].camera = Player::kNoCamera;
    ents_.flags[pi] = static_cast<u16>(ents_.flags[pi] & ~entity::flag::kCameraAway);
}

// ---------------------------------------------------------------------------- notes (server/note.hpp)

void Game::send_note(const Note& note, std::span<const u8> tail) {
    Note n = note;
    n.from = static_cast<u8>(dimension_);
    std::vector<u8> bytes(sizeof n + tail.size());
    std::memcpy(bytes.data(), &n, sizeof n);
    if (!tail.empty()) std::memcpy(bytes.data() + sizeof n, tail.data(), tail.size());
    box_.send(kHub, MailKind::kNote, bytes);
}

// `stopping`: these are the last, of a game that has left its loop. A place of this world that somebody gave up in another one is
// free, or it would be held for ever: the file of the places is still to be written. Everything else is for a game that goes on.
void Game::run_notes(bool stopping) {
    std::vector<std::vector<u8>> notes = std::move(notes_in_);
    notes_in_.clear();
    for (const std::vector<u8>& bytes : notes) {
        Note note;
        if (bytes.size() < sizeof note) continue;
        std::memcpy(&note, bytes.data(), sizeof note);
        const std::span<const u8> tail = std::span<const u8>(bytes).subspan(sizeof note);
        if (stopping && note.kind != Note::kPlaceFree) continue;
        switch (note.kind) {
            case Note::kPull: on_pull(note); break;
            case Note::kOwnerDied: owner_died({note.who_hi, note.who_lo}); break;
            case Note::kMapWatch: map_watched(note, tail); break;
            case Note::kMapPart: map_part(note, tail); break;
            case Note::kMapBanner: map_banner(note, tail); break;
            case Note::kHookGone: on_hook_gone(note); break;
            case Note::kSeesCredits: holder_is_lost({note.who_hi, note.who_lo}); break;
            case Note::kSays: say_to(note, tail); break;
            case Note::kSeeks: on_seeks(note, tail); break;
            case Note::kSeen: on_seen(note, tail); break;
            case Note::kPlaceFree: on_place_free(note); break;
            default: break;
        }
    }
}

// Another dimension's game asks for a player: a pearl of its landed there (ThrownEnderpearl.onHit). It goes, if
// it lives and does not sleep ("owner.canUsePortal(true)": a passenger too, and LivingEntity's adds "&& !isSleeping()")
// - there, still, turned as it is - and what the pearl does to it is done when it stands (Arrival::pearl).
void Game::on_pull(Note note) {
    const Uuid who{note.who_hi, note.who_lo};
    u32 pi = kNone;
    for (u32 i = 0; i < players_.size(); ++i)
        if (players_[i].uuid == who) pi = i;
    if (pi == kNone || (dirty_[pi] & kLeaving)) {
        // It has left this game since: the hub knows for where. (One that is nowhere is not asked for for ever.)
        if (++note.hops < 4) send_note(note, {});
        return;
    }
    if ((ents_.flags[pi] & entity::flag::kGone) || dead_or_dying(pi) || sleeping(pi)) return;
    const double to[3] = {note.x, note.y, note.z};
    if (note.home == dimension_)  // it came here in the meantime: as a pearl takes an owner of its own level
        return pearl_takes(pi, to, note.mite, note.cooldown);
    if (game_stands(note.home)) return;
    if (note.cooldown) set_portal_cooldown(pi);  // "if (this.isOnPortalCooldown()) owner.setPortalCooldown()"
    // "new TeleportTransition(level, teleportPos, Vec3.ZERO, 0.0F, 0.0F, Relative.ROTATION, DO_NOTHING)"
    Arrival a = exact_arrival(pi, note.x, note.y, note.z, kRelYRot | kRelXRot, ents_.yaw[pi], ents_.pitch[pi]);
    a.pearl = true;
    a.mite = note.mite;
    a.mite_at[0] = ents_.x[pi], a.mite_at[1] = ents_.y[pi], a.mite_at[2] = ents_.z[pi];
    a.mite_yaw = ents_.yaw[pi], a.mite_pitch = ents_.pitch[pi];
    mark_leaving(pi, note.home, a);
}

// A player died in another dimension: the pearls it has here are gone (ThrownEnderpearl.tick: "owner instanceof
// ServerPlayer && !owner.isAlive() && !wonGame && ENDER_PEARLS_VANISH_ON_DEATH" - discard).
void Game::owner_died(Uuid who) {
    for (usize i = shot_slots_.size(); i-- > 0 && pearls_vanish_;) {
        const Shot& s = shots_[shot_slots_[i]];
        if (s.kind == kShotPearl && s.has_owner && s.owner_uuid == who) remove_shot(shot_slots_[i]);
    }
    holder_is_lost(who);  // (and who it leads here is let go of: Leashable.tickLeash)
}

// ServerPlayer.teleport: "oldLevel.removePlayerImmediately(this, CHANGED_DIMENSION)", and stopUsingItem - of one
// that has died, PlayerList.respawn's removePlayerImmediately(DISCARDED), whose menus fell with it. Out of this
// level, at once: a player with no body (flag::kGone), as one that died and waits to come back. (One that is
// dying and is sent by a command leaves as the living do: removePlayerImmediately does not ask.)
void Game::take_out(u32 pi, Departure& d) {
    // (Out of the level already: dead, shown the credits, or on its way through to a third dimension.)
    if (ents_.flags[pi] & entity::flag::kGone) return;
    if (d.arrival.comes_back()) return player_gone(pi);
    if (UNLIKELY(sleeping(pi))) stop_sleep_in_bed(pi, true, true);
    // ("this.stopUsingItem()" stands behind the teleport: it is in the level it comes to that it is heard - arrive.)
    d.used = players_[pi].use;
    stop_using(pi, true);
    // What leaving the level tells its client vanilla sends behind `respawn`, the difficulty and the permission
    // level - where removePlayerImmediately stands in ServerPlayer.teleport: those bytes are taken out of this
    // loop's and go along (Departure::before). Player.remove: "super.remove(reason)" - ChunkMap.removeEntity:
    // whoever saw it is told that it is gone, and it is told the same of everything it saw (a remove_entities
    // each, for a level its client has let go of by then) - then its menus (the slots that took what its cursor
    // held, the lid of the chest it had open).
    const u32 before = out(pi).len;
    leave_push_grid(ents_.slot[pi]);
    tracker_.vanish(pi, out_.data());
    Locator::leaves(*this, pi);
    forget_near();
    close_menus_to_leave(pi);
    // (What came into its inventory last - out of its grid just now - vanilla's next look finds, in the level it goes to. Its own
    // menu goes along, but for what it has seen: that is all of it, from here on.)
    Criteria::look(*this, pi);
    d.before.append(out(pi).data + before, out(pi).len - before);
    out(pi).len = before;
    if (players_[pi].camera != Player::kNoCamera) set_camera(pi, pi);
}

// In vanilla the player is in the other level where the command that sent it ran: what its client sent behind
// that line - another line, a click - is read there, in its order. So of a player that is marked, nothing more
// is read here: it goes along, in front of what the connection sends until the reactor has handed it over
// (Traveller::strays), and is run where the player arrives. (Two lines "execute in ... run tp" read in one loop
// are two crossings, a loop apart - not one, and a line that finds nobody to send.)
// But for what is the connection's and no player's: a keep-alive and a ping are answered where they are read
// (ServerCommonPacketListenerImpl.handleKeepAlive, ServerGamePacketListenerImpl.handlePingRequest: neither asks
// for the game's thread - a vanilla server answers them from its network's, whatever the tick does to the player).
void Game::keep_for_arrival(u32 pi, const u8* body, u32 n) {
    namespace sbid = ids::play::sb;
    Reader rd(body, n);
    const u32 id = rd.varint();
    if (id == sbid::kKeepAlive || id == sbid::kPingRequest) return on_packet(pi, body, n);
    if (Departure* d = departure_of(pi)) d->early.add(body, n, Strays::kMaxCrossing);  // (too many: closed where it arrives)
}

Game::Departure* Game::departure_of(u32 pi) {
    if (!(dirty_[pi] & kLeaving)) return nullptr;
    const entity::Handle who = ents_.handle(pi);
    for (Departure& d : departures_)
        if (d.who == who) return &d;
    return nullptr;
}

// Player.remove(RemovalReason.CHANGED_DIMENSION): "inventoryMenu.removed(this); if (hasContainerOpen())
// doCloseContainer()". What is on the cursor of its own menu and in its crafting grid goes back into its
// inventory (AbstractContainerMenu.dropOrPlaceInInventory: of one that changes dimension, placed back -
// what does not fit falls where it stood, in the world it leaves); then the menu that is open is closed
// as ever, with no word to its client, whose screen the `respawn` closes.
void Game::close_menus_to_leave(u32 pi) {
    Player& p = players_[pi];
    p.menu.own_removed(menu_ctx(pi));
    if (p.menu.kind() != Menu::Kind::kInventory) return close_menu(pi, false);
    apply_effects(pi);
    touch_inventory(pi);
}

// Those marked in this loop go, each as it is now.
void Game::leave_marked() {
    std::vector<Departure> going;
    going.swap(departures_);
    for (Departure& d : going) {
        const u32 pi = ents_.resolve(d.who);
        if (pi >= players_.size()) continue;  // (it left the server meanwhile)
        dirty_[pi] &= static_cast<u8>(~kLeaving);
        Player& p = players_[pi];
        // One that died and asked to come back is dead, or it is no more what was sent; and a game that stood
        // when the player was marked stands now (both are looked at once a loop: this does not happen). It stays:
        // told what leaving told it and what the command that sent it said, and in the level again - but for one
        // whose death ended while it was marked (tick_vitals left that to where it would arrive): it ends here.
        const bool comes_back = d.arrival.comes_back();
        const bool asks = p.dead || p.respawn_whole;  // (dead - or back from the credits, which asks as the dead do)
        if ((comes_back && !asks) || game_stands(dimension_of(d.to))) {
            if (d.before.len) out(pi).append(d.before.data, d.before.len);
            if (d.after.len) out(pi).append(d.after.data, d.after.len);
            follow_bars(pi, d.bars, out(pi));
            if (comes_back && asks) wait_to_respawn(pi);  // (asked again with the next loop)
            if (!comes_back && death_over(pi)) {
                u32 row = pi;
                end_death(row);
            } else if (!comes_back) {
                ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~entity::flag::kGone) | entity::flag::kMoved);
                forget_near();
                enter_push_grid(ents_.slot[pi], ents_.x[pi], ents_.z[pi], entity_type::kInfo[entity_type::kPlayer].width);
                Locator::enters(*this, pi);
            }
            if (UNLIKELY(d.arrival.rides)) sit_again(pi, d);
            // ...and what it sent behind the mark is read here after all.
            if (UNLIKELY(d.early.full))  // (more than is kept: closed)
                post(p.reactor, {p.slot, p.gen, OutKind::SendClose, 0, nullptr});
            else if (!d.early.bytes.empty())
                run_strays({p.reactor, p.slot, p.gen}, d.early);
            continue;
        }
        leave(pi, d);
    }
}

void Game::leave(u32 pi, Departure& d) {
    const u32 seat = ents_.slot[pi];
    const u32 to_dimension = dimension_of(d.to);
    LOG_DEBUG("%s goes from %.*s to %.*s", players_[pi].name.c_str(), static_cast<int>(dim_.name.size()), dim_.name.data(),
              static_cast<int>(kDimensions[to_dimension].name.size()), kDimensions[to_dimension].name.data());
    // (Whom it leads here waits for it - but one that died, or saw the credits, does not come back: server/entities/leashes.cpp.)
    // (...nor does who watches: it held none a moment ago, and whom it led has only not had its tick since.)
    holder_leaves(pi, !players_[pi].dead && !players_[pi].respawn_whole && !players_[pi].spectator());
    // (What it got off here and its file still has as what it rides goes into a chunk's bytes here: no file of its says anything
    // of this world any more.)
    vehicle_let_go(pi);
    players_[pi].let_go_tick = 0;
    std::unique_ptr<Traveller> t = pack_traveller(pi, d);
    Player& p = players_[pi];

    // ---- the stream: what this loop wrote for it is the last this game sends it, posted ahead of the flush
    // (kick() is the precedent) - and behind it the connection is the other game's. The reactor answers
    // with Routed, to this game first: until then what the connection sends is read here.
    if (base::ByteBuf* b = out_[pi]; b->len) {
        b->tag = net::buf_tag(owner_);
        post(p.reactor, {p.slot, p.gen, OutKind::Send, 0, b});
        out_[pi] = pool_.get(kOutInitial);
    }
    post(p.reactor, {p.slot, p.gen, OutKind::Route, d.to, nullptr});
    t->transport.threshold = p.threshold;

    // ---- the roster: this game's players go on seeing it in their tab lists - it is on the server - and
    // whoever joins here is told of it as of everyone who is elsewhere. (The hub tells the games that
    // neither have it nor get it; the game it goes to drops its row when it takes the player.)
    Roster::Row row;
    row.dimension = static_cast<u8>(to_dimension);
    row.mode = static_cast<u8>(p.mode);
    row.latency_ms = p.latency_ms;
    row.listed_ns = p.listed_ns;
    row.seen_credits = p.seen_credits;
    row.uuid = p.uuid;
    row.address = p.address;
    row.name = p.name;
    row.profile = p.profile_wire;
    if (p.chat_session) row.chat_session.assign(p.chat_session->told().begin(), p.chat_session->told().end());
    others_.put(seat, std::move(row));

    // ---- the Player itself, moved - and its row out of every table (whoever saw it: remove_entities).
    slot_to_player_[p.reactor][p.slot] = kNone;
    static_cast<Crossing&>(*t->session).player = std::move(p);
    p.listens = 0;  // (its advancements went with it: whatever happens to what is left asks for none)
    drop_player_row(pi);
    update_sleeping_player_list();  // ServerLevel.EntityCallbacks.onTrackingEnd
    Departed& gone = departed_.emplace_back();
    gone.traveller = std::move(t);
    // What everyone hears, it has heard from this game up to here: every record this game had read of the hub's
    // and every one it had said itself. The hub says the rest to it where it arrives (Hub::on_travel).
    gone.travel = {d.to, heard_, said_};
}

// A player as a traveller: written as a file writes it, and what no file holds beside that. Everything but the Player itself,
// which is moved when its last bytes have gone (leave). What a traveller may not carry is seen to here:
//   no stack as a stack    item::Patches is a thread's: the stacks are in the file's bytes, and the Player
//                          that is moved holds none;
//   no index into this game  a menu that is open is closed, the entity it looked through is let go;
//   no count of this game's ticks as it is   the three counts go along, and every count the Player holds
//                          is moved by the difference where it arrives (rebase).
// A handle needs nothing: it resolves to nothing there.
std::unique_ptr<Traveller> Game::pack_traveller(u32 pi, Departure& d) {
    const u32 seat = ents_.slot[pi];
    auto t = std::make_unique<Traveller>();
    auto c = std::make_unique<Crossing>();
    {
        const Player& p = players_[pi];
        t->conn = {p.reactor, p.slot, p.gen};
    }
    t->seat = seat;
    t->arrival = d.arrival;
    t->strays = std::move(d.early);  // (what it sent behind the mark; what it sends from here on follows: departed_record)

    // (It is out of this level since it was marked: take_out.)
    t->before_position.assign(d.before.data, d.before.data + d.before.len);
    // (It holds no map here any more: where it arrives it is told anew. Who died, or saw the credits, is another ServerPlayer
    // there, and no holder of what this one held.)
    if (UNLIKELY(!maps_.empty())) leave_maps(pi, !d.arrival.comes_back());
    t->after.assign(d.after.data, d.after.data + d.after.len);
    // Its tab list is this game's roster as it is now: its own players (this one among them) and the rows of
    // those that are elsewhere.
    t->tab.reserve(players_.size() + others_.count());
    for (u32 q = 0; q < players_.size(); ++q) {
        const auto& chat = players_[q].chat_session;
        t->tab.push_back(
            {ents_.slot[q], players_[q].uuid, static_cast<u8>(players_[q].mode), chat ? chat::session_id(chat->told()) : Uuid{}});
    }
    others_.each_seat(
        [&](u32 at, const Roster::Row& row) { t->tab.push_back({at, row.uuid, row.mode, chat::session_id(row.chat_session)}); });
    t->bars = std::move(d.bars);
    t->scores_told = scores_told_, t->scores_seen = scores_seen_;

    // ---- its body, as a file keeps one. Its pearls stay in this world: they are not its file's while it is
    // on the server (docs/conventions/dimensions.md, step 8: where one lands for an owner who is elsewhere).
    Player& p = players_[pi];
    PlayerData data;
    fill_player_data(pi, data, false);
    data.vehicle = std::move(d.vehicle);  // (what it rides and has with it: there with it, or in its file if it comes to nothing)
    player_scratch_.clear();
    write_player(player_scratch_, data);
    t->has_file = true;
    t->file.assign(player_scratch_.data, player_scratch_.data + player_scratch_.len);

    // ---- what no file holds
    c->view = pview_[pi];
    c->chat = chat_relay_.pack(chat_to_[pi], seat);
    c->chat_visibility = chat_visibility_[pi];
    c->chunks_desired = senders_[pi].desired;
    c->chunks_quota = senders_[pi].quota;
    c->chunks_unacked = senders_[pi].unacked;
    c->chunks_max_unacked = senders_[pi].max_unacked;
    c->menu_state = p.menu.own_state_id();
    c->shared_flags = ents_.shared_flags[pi];
    c->pose = ents_.pose[pi];
    c->skin_parts = ents_.skin_parts[pi];
    c->main_hand = ents_.main_hand[pi];
    c->data_dirty = ents_.dirty[pi];
    c->attributes_to_sync = ents_.attrs.to_sync(seat);
    for (u64 touched = ents_.attrs.touched(seat); touched; touched &= touched - 1) {
        const u32 a = static_cast<u32>(std::countr_zero(touched));
        std::vector<std::string> kept;
        ents_.attrs.each_modifier(seat, a, true, [&](std::string_view id, double, u32) { kept.emplace_back(id); });
        ents_.attrs.each_modifier(seat, a, false, [&](std::string_view id, double amount, u32 operation) {
            if (std::find(kept.begin(), kept.end(), id) != kept.end()) return;
            c->transients.push_back({static_cast<u8>(a), static_cast<u8>(operation), amount, std::string(id)});
        });
    }
    if (seat < movers_.size()) {
        const Mover& mv = movers_[seat];
        c->vitals = mv.vitals;
        c->age = entity_tick_ - mv.born;
        c->move_dist = mv.body.move_dist, c->next_step = mv.body.next_step;
        c->in_water = mv.body.in_water, c->came_down = mv.body.vertical_collision_below;
        c->chimed = mv.chimed, c->chime = mv.chime;
        c->quick = mv.quick, std::copy_n(mv.boots_at, 3, c->boots_at);
        if (UNLIKELY(enchants_ != nullptr))
            for (const Enchants::AtWork& a : Enchants::leaves(*this, seat)) c->at_work.push_back(Enchants::packed(a));
    }
    // (Who hurt it is an entity of this world, whose handle names nobody where it goes. The two that vanilla keeps as a
    // reference it is still hurt by: found there by their UUID, if they come after it - or here, if it comes back.)
    c->vitals.by_player.at = 0, c->vitals.by_mob.at = 0, c->vitals.last_damage_by = 0, c->vitals.hurt_mob = 0;
    c->tick = tick_, c->time = time_, c->entity_tick = entity_tick_;
    if (const InPortal* st = in_portal(pi); st && st->process)
        c->portal = static_cast<u8>(st->kind) + 1, c->portal_time = st->time;
    c->used = d.used;
    if (UNLIKELY(!packs_->lines.empty())) Packs::send_along(*this, pi, c->waiting);
    if (UNLIKELY(!rewards_late_.empty())) take_late_rewards(pi, c->rewards);

    // ---- and the Player, which leave() moves: without a stack, and with nothing that names a thing here.
    p.menu = Menu{};
    for (ItemStack& stack : p.ender) stack = {};
    p.open_data[0] = p.open_data[1] = kNone;
    p.open_ender = false;
    p.open_entity = 0;
    p.steers = 0;
    p.camera = Player::kNoCamera;
    p.respawn_waiting = false;
    p.spawn_search = {};
    p.jump_waits = false;
    p.debug_told = 0;  // (the minds of this world: where it arrives it is told of that one's)
    // (But for Player::fishing, which goes along: a handle says which dimension it is of, and there the hook is out still.)
    t->session = std::move(c);
    return t;
}

// ---------------------------------------------------------------------------- the reactor's word

// A record of a connection whose player has left here and whose Routed has not been read: its packets go
// along with the player, its Leave says the player closed on the way, its Routed that the traveller may be
// mailed. False: of no such connection.
bool Game::departed_record(u32 ri, const InHeader& h, const u8* payload, u32 plen) {
    const ConnId conn{ri, h.slot, h.gen};
    for (Departed& d : departed_) {
        if (d.routed || !(d.traveller->conn == conn)) continue;
        switch (h.kind) {
            case InKind::Packet: d.traveller->strays.add(payload, plen, Strays::kMaxCrossing); break;
            case InKind::Leave: d.traveller->closed = true; break;
            case InKind::Routed: d.routed = true; break;
            default: break;
        }
        return true;
    }
    return false;
}

// A reactor's port, read at a loop's end: what is of a connection on its way out is acted on (above);
// everything else is copied, in its order, for the next loop's drain - nothing is acted on out of its
// place in the loop.
void Game::read_ahead(u32 ri) {
    base::SpscBytes& in = reactors_[ri]->inbound(owner_);
    const u8* rec;
    u32 n;
    bool any = false;
    while (in.front(rec, n)) {
        InHeader h;
        std::memcpy(&h, rec, sizeof h);
        if (!departed_record(ri, h, rec + sizeof h, n - static_cast<u32>(sizeof h))) {
            std::vector<u8>& carry = carry_[ri];
            const usize at = carry.size();
            carry.resize(at + sizeof n + n);
            std::memcpy(carry.data() + at, &n, sizeof n);
            std::memcpy(carry.data() + at + sizeof n, rec, n);
        }
        in.pop(n);
        any = true;
    }
    if (any) in.release();
}

// Who left in this loop - or in an earlier one, and the reactor had not said yet - is the hub's to hand on
// when its Routed has been read: only then has this game read everything the connection sent it. The
// reactor was woken with the Route and answers in microseconds; a game that paces itself gives it a
// quarter of a millisecond and lets the next loop's drain find what came later. A conducted game waits
// until it has come: what a frozen server does in which loop must not depend on a reactor's hurry (a
// probe counts loops) - and so does a game that stops, which has no next loop.
void Game::finish_departures() {
    const bool patient = rate_.frozen || rate_.sprinting() || hub_stop_ || stop_requested_;
    const auto waiting = [&] {
        return std::any_of(departed_.begin(), departed_.end(), [](const Departed& d) { return !d.routed; });
    };
    const u64 until = base::now_ns() + (patient ? kPatientNs : kRoutedWaitNs);
    for (u32 spins = 0; waiting(); ++spins) {
        for (u32 ri = 0; ri < reactors_.size(); ++ri) read_ahead(ri);
        if (!waiting() || base::now_ns() >= until) break;
        if ((spins & 63) == 0)
            for (const Departed& d : departed_)
                if (!d.routed) reactors_[d.traveller->conn.reactor]->wake();
        std::this_thread::yield();
    }
    bool mailed = false;
    for (usize i = 0; i < departed_.size();) {
        Departed& d = departed_[i];
        if (!d.routed) {
            if (!d.late) d.late = true, ++sent_on_late_;
            ++i;
            continue;
        }
        ++sent_on_;
        box_.send_as(kHub, MailKind::kTravel, d.travel, {}, std::move(d.traveller));
        // ...and what the hub wanted of it meanwhile, back to the hub behind it: the roster then says who has it.
        for (const HubWord& word : d.held) box_.send(kHub, word.kind, word.bytes);
        departed_.erase(departed_.begin() + static_cast<std::ptrdiff_t>(i));
        mailed = true;
    }
    if (mailed) box_.flush();
    if (UNLIKELY(patient && !departed_.empty())) {
        // The reactor answers a Route of a connection this game owns, always: this is a bug. Nothing waits
        // for it for ever - the connection is nobody's, and its client gives up.
        LOG_ERROR("%zu connections were sent on and the reactor never said so: dropped", departed_.size());
        departed_.clear();
    }
}

// ---------------------------------------------------------------------------- arriving

// Every count of ticks the Player holds, moved from the counts of the game it left to this game's: what
// it means is how long ago, or how long yet. (What is counted in the player's own ticks - its arm, its
// cooldowns, its mining, its fight - is the player's, and stays.) kNever stays never; "it has loaded" stays so.
void Game::rebase(Player& p, const Crossing& c) const {
    const auto move = [&](u64& at) {
        if (at != kNever) at = at - c.tick + tick_;
    };
    if (p.loaded_at_tick != 0) move(p.loaded_at_tick);
    move(p.back_tick);
    if (p.back_pass != kNever) p.back_pass = p.back_pass - c.entity_tick + entity_tick_;
    move(p.swing_tick);
    move(p.jump_tick);
    move(p.quick_said.at);
    move(p.wrong_said.at);
    move(p.awaiting_loop);
    move(p.drop_spam_tick);
    move(p.heavy_inflow_tick);
    move(p.copied_tick);
    move(p.menu_told_tick);
    move(p.maps_made.as_of);
    move(p.maps_carried.as_of);
    p.lodestones_sought.clear();  // (by numbers of the other game's store)
    move(p.lodestone_sought_at);
    move(p.command_spam_tick);
    move(p.chat_spam_tick);
    move(p.loud_tick);
    move(p.take_sound_tick);
    move(p.saved_tick);
    for (Player::Stabbed& s : p.stabbed) s.at = s.at - c.time + time_;
    p.shouldered_at += static_cast<i64>(time_) - static_cast<i64>(c.time);
}

// The player of a traveller, a row of this game's: its Player as it was, its body out of its file - where
// its arrival says, or (of one that died and comes back) nowhere yet.
u32 Game::unpack_traveller(Traveller& t, Crossing& c, PlayerData& data) {
    const Arrival& a = t.arrival;
    const bool exact = a.kind == Arrival::kExact && !t.goes_on;
    rebase(c.player, c);
    // (Its answer to a keep-alive may be among what waits until this game says its first word: it has another fifteen seconds
    // from here. What its latency is worked out of, when it was asked, stays.)
    if (c.player.keepalive_pending) c.player.keepalive_due_ns = base::now_ns() + kKeepAliveEveryNs;
    c.player.saved_hash = 0;  // (what the disk holds names another dimension: its next save is written)
    // What it may do is what this game's copy of the operators says (MinecraftServer.getProfilePermissions): a
    // word of the hub's that came while it was on its way found it in neither game.
    const u32 op = find_op(c.player.uuid);
    c.player.level = op != kNone ? ops_[op].level : static_cast<u8>(cmd::kAll);
    const u32 pi = seat_player(std::move(c.player), t.seat, exact ? a.x : data.x, exact ? a.y : data.y, exact ? a.z : data.z,
                               exact ? a.yaw : data.yaw, exact ? a.pitch : data.pitch, c.view, c.chat_visibility, exact);
    Player& p = players_[pi];
    if (UNLIKELY(p.records.recipes.of() != library_->recipes))
        follow_recipes(p);  // (one game takes a `/reload` over after the other)
    const u32 seat = t.seat;
    if (UNLIKELY(!c.rewards.empty())) bring_late_rewards(pi, c.rewards);
    // (Of a game that had another library than this one: a `/reload` was under way.)
    if (UNLIKELY(&p.records.advancements.of() != &advancement::tables()) && p.records.advancements.renumber())
        p.listens = p.records.advancements.listens();
    // (What of its advancements changed over there and nobody told it: this game's to tell.)
    if (UNLIKELY(p.records.advancements.noted)) advancements_changed_.push_back(ents_.handle(pi));
    chat_relay_.unpack(c.chat, chat_to_[pi]);
    // (Of whoever has another session by now its client has heard nothing.)
    for (const chat::Carried::Heard& heard : c.chat.heard) {
        const u32 row = ents_.by_slot(heard.seat);
        const bool here = row < players_.size();
        const Roster::Row* const other = here ? nullptr : others_.row(heard.seat);
        const std::span<const u8> told = other                                ? std::span<const u8>(other->chat_session)
                                         : here && players_[row].chat_session ? players_[row].chat_session->told()
                                                                              : std::span<const u8>();
        if ((here ? players_[row].uuid : other ? other->uuid : Uuid{}) == heard.player && chat::session_id(told) == heard.session)
            chat_relay_.heard(heard, t.seat);
    }
    senders_[pi].desired = c.chunks_desired;
    senders_[pi].quota = c.chunks_quota;
    senders_[pi].unacked = c.chunks_unacked;
    senders_[pi].max_unacked = c.chunks_max_unacked;
    dirty_[pi] = kAttrDirty;  // (no new player: what its first tick would do has been done long ago)
    p.menu.set_own_state_id(c.menu_state);

    // ---- its body: the file's part, then what the entity tables held beside that.
    take_saved(pi, data, false);
    for (const Crossing::Transient& m : c.transients)
        if (ents_.attrs.has(seat, m.attribute) && !ents_.attrs.has_modifier(seat, m.attribute, m.id))
            ents_.attrs.add_modifier(seat, m.attribute, entity::make_modifier(m.id, m.amount, m.operation), false);
    attributes_loaded(pi);
    show_equipment(pi);                                 // (nobody sees it yet: what it wears is known before anybody does)
    ents_.set_health(pi, std::max(data.health, 0.0f));  // (as it was: nothing holds it to a most it has not had a tick to find)
    ents_.set_score(pi, data.score);
    if (data.absorption != 0.0f) ents_.set_absorption(pi, data.absorption);
    if (!data.effects.empty()) load_effects(pi, std::move(data.effects));
    Mover& mv = movers_[seat];
    mv.body.fire_ticks = data.fire;
    mv.body.fall_distance = data.fall_distance;
    // (By a portal: what its file says - the new level is told nothing of the ground.)
    const bool on_ground = exact && !t.placed.keep_ground ? a.on_ground : data.on_ground;
    mv.body.on_ground = on_ground;
    ents_.set_air(pi, std::min<i32>(data.air, ents_.max_air(pi)));
    if (data.frozen > 0) ents_.set_frozen(pi, std::min(data.frozen, 140));
    // Entity.portalCooldown and portalProcess: the same ServerPlayer's, in whatever level it is.
    if (data.portal_cooldown > 0) ents_.make_cold(pi).portal_cooldown = data.portal_cooldown;
    if (c.portal != 0) {
        InPortal& st = watch_portal(pi);
        st.process = true, st.inside = false;
        st.kind = static_cast<PortalKind>(c.portal - 1);
        st.time = c.portal_time;
    } else if (data.portal_cooldown > 0) {
        watch_portal(pi);
    }
    mv.vitals = c.vitals;
    // (When it was hurt last is by the other game's clock.)
    if (c.vitals.has_last_damage) mv.vitals.last_damage_stamp = c.vitals.last_damage_stamp - c.time + time_;
    if (c.vitals.arrows != 0) ents_.make_cold(pi).arrows = c.vitals.arrows;  // (...what whoever sees it is shown of them)
    if (c.vitals.stingers != 0) ents_.make_cold(pi).stingers = c.vitals.stingers;
    mv.born = entity_tick_ - c.age;
    // How it walks: on from where it was. And it is no new entity, whose first look at the water it is in makes no splash
    // (Entity.firstTick).
    mv.body.move_dist = c.move_dist, mv.body.next_step = c.next_step;
    mv.body.in_water = c.in_water, mv.body.first_tick = false;
    mv.body.vertical_collision_below = c.came_down;
    mv.chimed = c.chimed, mv.chime = c.chime;
    // Its boots are the ones it wore (show_equipment took them for new): what they do to it they do still - the modifiers came
    // with the others -, and are run where it is in another block than it was in there.
    mv.boots &= static_cast<u8>(~Mover::kBootsFresh);
    mv.quick = c.quick, std::copy_n(c.boots_at, 3, mv.boots_at);
    if (UNLIKELY(enchants_ != nullptr)) {
        std::vector<Enchants::AtWork> at_work;
        for (const u64 one : c.at_work) at_work.push_back(Enchants::unpacked(one));
        Enchants::arrives(*this, ents_.slot[pi], std::move(at_work));
    }
    ents_.shared_flags[pi] = c.shared_flags;
    ents_.pose[pi] = c.pose;
    if (UNLIKELY(p.spin.ticks > 0)) ents_.living_flags[pi] |= entity::living_flag::kSpinAttack;  // (the same trident takes it on)
    ents_.skin_parts[pi] = c.skin_parts;
    ents_.main_hand[pi] = c.main_hand;
    if (p.spectator()) ents_.flags[pi] |= entity::flag::kSpectator;
    if (UNLIKELY(p.shouldered))  // (who sits on it came along with its Player; what is shown of them is this table's)
        for (u32 side = 0; side < 2; ++side) put_on_shoulder(pi, side, std::move(p.shoulders[side].tag));
    // The modifiers ServerPlayer.updatePlayerAttributes keeps are the constants themselves again - it asks whether
    // the one that is there is the very one it would put, and puts it anew, and tells of it, where it is not.
    update_player_attributes(pi);
    if (exact) {
        put_down(pi, a.vx, a.vy, a.vz);
        p.own.on_ground = on_ground;
        ents_.head_yaw[pi] = a.yaw;
        ents_.flags[pi] = static_cast<u16>((ents_.flags[pi] & ~entity::flag::kOnGround) |
                                           (on_ground ? entity::flag::kOnGround : 0) | entity::flag::kMoved);
        tracker_.created_on_ground(pi);
        tracker_.created_with_velocity(pi);  // (a new ServerEntity: whoever sees it come is told how it moves)
    }
    // What its client knows of it, it knows: the same entity as a loop ago, to its client (`respawn` keeps
    // its data and its attributes: dataToKeep 3) and to vanilla, where no data is dirty because a level
    // changed. So nothing is to be told but what its last loop there changed and had told nobody yet.
    // (Whoever sees it here is shown all of it, as of any entity that comes into view.)
    ents_.dirty[pi] = c.data_dirty;
    ents_.attrs.synced(seat);
    ents_.flags[pi] &= static_cast<u16>(~entity::flag::kAttrSync);
    for (u64 told = c.attributes_to_sync; told; told &= told - 1) {
        const u32 attribute = static_cast<u32>(std::countr_zero(told));
        if (!ents_.attrs.has(seat, attribute)) continue;
        ents_.attrs.resync(seat, attribute);
        attribute_changed(pi, attribute);
    }
    return pi;
}

// Somebody who was a player in another dimension a loop ago is one here: ServerPlayer.teleport, from
// "isChangingDimension = true" on - what stands before it there (the old level's side) was the other
// game's to do. The first of two steps: settle() is the second, when everyone this loop brought is here.
void Game::arrive(Traveller& t) {
    Crossing& c = static_cast<Crossing&>(*t.session);
    PlayerData data;
    if (UNLIKELY(!read_player(t.file, data))) {
        // (Bytes this server wrote a loop ago: a bug. It is put out, and keeps what its file had.)
        LOG_ERROR("%s arrived from another dimension with a file that cannot be read", c.player.name.c_str());
        Strays kept;
        routed_.take(t.conn, kept);
        t.session.reset();
        return turn_away(t, "multiplayer.disconnect.generic");
    }
    others_.drop(t.seat);                 // a player here, and no row of somebody who is elsewhere
    t.vehicle = std::move(data.vehicle);  // (arrive_mounted, when everybody of this loop is here)
    if (t.arrival.kind == Arrival::kBounce) {
        // It could be placed nowhere where it was sent, and is back: where it left, as its file has it.
        Arrival& back = t.arrival;
        back.kind = Arrival::kExact;
        back.x = data.x, back.y = data.y, back.z = data.z;
        back.yaw = back.told_yaw = data.yaw, back.pitch = back.told_pitch = data.pitch;
        back.vx = back.vy = back.vz = 0.0;
        back.relatives = 0;
        t.placed = {};
        t.placed.keep_ground = true;
    }
    const Arrival a = t.arrival;
    const u32 pi = unpack_traveller(t, c, data);
    t.owed_until = static_cast<u32>(owed_.size());  // (what is said to everybody from here on is said to it)
    Player& p = players_[pi];
    if (UNLIKELY(!c.waiting.empty())) Packs::arrive(*this, pi, std::move(c.waiting));
    if (UNLIKELY(p.packs_told != library_->parts)) packs_->telling = true;
    LOG_DEBUG("%s arrives in %.*s", p.name.c_str(), static_cast<int>(dim_.name.size()), dim_.name.data());
    // Who came, went or changed its game mode while it was between the two games: its tab list first - whoever
    // it is shown below, its client has an entry for (it drops an add_entity of a player it has none for).
    tell_tab(pi, t);
    // ...and what changed of the bars it sees. At once: it is a player of its bars from here on, and a line that somebody who
    // arrives with it typed on the way may change one before this one is settled. (A client keeps its bars over a `respawn`.)
    follow_bars(pi, t.bars, out(pi));
    Scores::catch_up(*this, pi, t.scores_told, t.scores_seen);  // (...nor is the scoreboard told anew)

    if (t.goes_on) {
        // Its place turned out to be in yet another dimension (a respawn anchor that is no more, and the world's
        // spawn elsewhere): it is here as one that died and comes back is - with no body, shown nothing - and goes
        // on with this loop's end, with what leaving the first level told it. (A game that takes nobody - the
        // server stops - leaves it here: put out with everyone, and kept where its file says.)
        Arrival on = a;
        on.kind = t.placed.on_kind;
        on.from = static_cast<u8>(dimension_);
        if (on.left == Arrival::kNoOther) on.left = data.dimension;
        if (mark_leaving(pi, t.placed.on, on)) {
            Departure& d = *departure_of(pi);
            d.vehicle = std::move(t.vehicle);
            d.before.append(t.before_position.data(), t.before_position.size());
            d.after.append(t.after.data(), t.after.size());
            t.after.clear();
        } else if (UNLIKELY(on.rides)) {
            Departure stays;
            stays.arrival = on, stays.vehicle = std::move(t.vehicle);
            sit_again(pi, stays);
        }
    } else if (a.kind == Arrival::kExact) {
        p.changing_dimension = true;
        holder_is_back(pi);  // (server/entities/leashes.cpp)
        // "if (transition.missingRespawnBlock()) connection.send(new ClientboundGameEventPacket(NO_RESPAWN_BLOCK_AVAILABLE, 0))"
        if (t.placed.missing_respawn) send(pi, cb::GameEvent{cb::GameEvent::kNoRespawnBlockAvailable, 0});
        cb::Respawn packet{};
        fill_respawn(packet, p, 3);  // (KEEP_ALL_DATA: its attributes' modifiers and its entity data)
        send(pi, packet);
        send(pi, cb::ChangeDifficulty{static_cast<u8>(difficulty_)});
        send_permission_level(pi);  // PlayerList.sendPlayerPermissionLevel: its level, and the commands it may use here
        // oldLevel.removePlayerImmediately: what leaving that level told it - of what it saw, of its menus.
        if (!t.before_position.empty()) out(pi).append(t.before_position.data(), t.before_position.size());
        // connection.teleport(PositionMoveRotation.of(transition), transition.relatives())
        await_answer(pi);
        reset_position(pi);
        send(pi, cb::PlayerPosition{p.teleport_id, a.x, a.y, a.z, 0, 0, 0, a.told_yaw, a.told_pitch, a.relatives});
        // newLevel.addDuringTeleport -> ChunkMap.addEntity: the view is the player's from here on
        // (updatePlayerStatus), and it is shown to whoever is to see it, and shown what it is to see, at once -
        // which is everything that stands in a chunk it does not wait for: a chunk that is loaded is one it
        // waits for, so what was here before it is shown with the level's tick, behind its chunk; who came with
        // it into chunks that are not there yet is shown here.
        apply_view(pi, pcx_[pi], pcz_[pi], pview_[pi]);
        prepare_tracker();
        tracker_.appear(pi, out_.data());
        // "this.triggerDimensionChangeTriggers(oldLevel)" - and, a little before it, "if (lastDimension == Level.OVERWORLD &&
        // newLevel.dimension() == Level.NETHER) enteredNetherPosition = position()": where it stood as it left, as its file has
        // it. (One that could be placed nowhere, and is back, has changed none.)
        const u32 old = a.left == Arrival::kNoOther ? data.dimension : a.left;
        if (LIKELY(old != dimension_)) Tracks::changed_dimension(*this, pi, old, {data.x, data.y, data.z});
        if (UNLIKELY(c.used.item != 0)) stop_used_before(pi, c.used);  // "this.stopUsingItem()"
        send(pi, cb::PlayerAbilities{p.abilities().flags});
        send_level_info(pi);
        // PlayerList.sendAllPlayerInfo: "inventoryMenu.sendAllDataToRemote(); resetSentInfo(); set_held_slot".
        p.menu.send_all(out(pi), p.threshold);
        send(pi, cb::SetHeldSlot{p.menu.inv.selected});
        send_active_effects(pi);      // PlayerList.sendActivePlayerEffects
        send_post_effects(pi);        // "this.sendPostEffects()"
        after_arrival(pi, t.placed);  // "transition.postTeleportTransition().onTransition(this)"
        // "lastSentExp = -1; lastSentHealth = -1.0F; lastSentFood = -1": its next tick tells it all three.
        p.sent_xp = Player::kXpUnsent;
        p.sent_health = -1.0f;
        p.sent_food = -1;
        // One that was dying when it was sent, and whose twentieth tick came in the loop it left in: in vanilla
        // it was here in that tick, and its death ended here (tick_vitals left it to this place).
        if (UNLIKELY(death_over(pi))) {
            u32 row = pi;
            end_death(row);
        }
        // What whoever sent it does behind the teleport (Arrival: bits and numbers). A pearl of its that landed
        // here - the endermite where it stood, in vanilla made before it is sent; a spectator at what it is to
        // look through (ServerPlayer.setCamera: the packet, behind the teleport that brought it); a spectator
        // that followed its camera ("setCamera(null)": the teleport to where it is, and its own eyes).
        if (UNLIKELY(a.pearl)) {
            const entity::Handle who = ents_.handle(pi);
            if (a.mite && !ents_.full()) {
                const u32 made =
                    ents_.by_slot(summon(entity_type::kEndermite, a.mite_at[0], a.mite_at[1], a.mite_at[2], a.mite_yaw));
                ents_.pitch[made] = a.mite_pitch;
            }
            const double at[3] = {a.x, a.y, a.z};
            if (const u32 row = ents_.resolve(who); row != kNone) pearl_lands_with(row, at);
        } else if (UNLIKELY(a.has_camera)) {
            if (const u32 row = entity_with(a.camera); row != kNone && row != pi) set_camera(pi, row, false);
        } else if (UNLIKELY(a.own_eyes)) {
            teleport(pi, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0, ents_.yaw[pi], ents_.pitch[pi], false);
            send(pi, cb::SetCamera{ents_.net_id(pi)});
        }
    } else {
        // It died and comes back where its place is - here: a player with no body, as it was where it died
        // (flag::kGone). It asks (Game::respawn) behind this loop's arrivals, as one whose chunks were on their
        // way asks again.
        wait_to_respawn(pi);
        p.no_respawn_block = a.kind == Arrival::kSpawn;
        holder_is_lost(p.uuid);  // (it is another ServerPlayer from here on)
    }
    update_sleeping_player_list();  // ServerLevel.EntityCallbacks.onTrackingStart
}

// In between, "newLevel.addDuringTeleport(newEntity); for (Entity newPassenger : newPassengers)
// newPassenger.startRiding(newEntity, true, false)": what is ridden is there behind those who ride it, and they get on in the
// order they sat - whoever came first of them, for who sits in front steers. First whoever has it with it, then all of them.
void Game::arrive_mounted() {
    const auto here = [&](const Traveller& t) {  // (it is a player here, and stays: arrive)
        if (t.waits || !t.session || !t.arrival.rides || t.goes_on) return kNone;
        const u32 pi = slot_to_player_[t.conn.reactor][t.conn.slot];
        return pi == kNone || players_[pi].gen != t.conn.gen ? kNone : pi;
    };
    for (const auto& t : arrivals_) {
        const u32 pi = here(*t);
        if (pi == kNone || t->vehicle.empty()) continue;
        const Arrival& a = t->arrival;
        // (What comes back is of this game's own clock: it never left.)
        const i64 ahead = a.clock == dimension_ ? 0 : static_cast<i64>(time_ - a.wrote);
        Uuid on{};
        const u32 slot = make_vehicle(pi, t->vehicle, t->vehicle_at.as_saved ? nullptr : &t->vehicle_at, ahead, on);
        if (slot != kNone) after_arrival(ents_.by_slot(slot), t->vehicle_at);
    }
    std::vector<std::pair<u32, u32>> order;  // the place each had, and which of the arrivals it is
    for (u32 i = 0; i < arrivals_.size(); ++i)
        if (here(*arrivals_[i]) != kNone) order.emplace_back(arrivals_[i]->arrival.place, i);
    std::sort(order.begin(), order.end());
    for (const auto& [place, i] : order)
        if (const u32 pi = here(*arrivals_[i]); pi != kNone && !(ents_.flags[pi] & entity::flag::kGone))
            if (const u32 on = ents_.find(arrivals_[i]->arrival.mount); on != kNone) start_riding(pi, on, true, false);
}

// What it is to ride: here, or here with this very loop? It left in the loop this one left in, but each waits for its own
// connection's reactor to let it go (finish_departures): a loop apart, if at all. One that does not come - whoever had it with it
// left the server on the way - is not waited for for ever.
bool Game::mount_is_coming(const Traveller& t) {
    constexpr u32 kPatience = 20;
    if (!t.arrival.rides || t.arrival.carries || ents_.find(t.arrival.root) != kNone || t.waited >= kPatience) return false;
    return std::none_of(arrivals_.begin(), arrivals_.end(), [&](const auto& other) {
        return !other->waits && other->arrival.rides && other->arrival.carries && other->arrival.root == t.arrival.root;
    });
}

// It goes nowhere after all (leave_marked, or the server stops): what it rode is here again, as it left, and so is it on that.
void Game::sit_again(u32 pi, const Departure& d) {
    Uuid on{};
    if (!d.vehicle.empty()) make_vehicle(pi, d.vehicle, nullptr, 0, on);
    if (const u32 row = ents_.find(d.arrival.mount); row != kNone) start_riding(pi, row, true, false);
}

// The second step: what was said behind its teleport - where it looks, the answer of the command that sent it:
// vanilla's command says that when all it sent are there - then what the server heard while it was between the
// two games, each thing once and what one game said in the order it said it: what the game it left had not read
// or said when it went - the hub's to say, in this very mail (MailKind::kFor); what this game said and the hub
// had not read when it handed the player on; and what this game read of the hub's mail behind the arrival,
// before the player was one, or said itself since. (What its connection did on the way comes when all who arrive in this loop
// have been told that much: admit_arrivals.)
void Game::settle(Traveller& t) {
    Strays& kept = t.kept;
    routed_.take(t.conn, kept);
    const u32 pi = slot_to_player_[t.conn.reactor][t.conn.slot];
    if (UNLIKELY(pi == kNone || players_[pi].gen != t.conn.gen)) return;  // (arrive made it a moment ago)
    if (!t.after.empty()) out(pi).append(t.after.data(), t.after.size());
    // (A line of chat is held against how far it has heard its speaker, there and in this list: chat::Relay.)
    chat_relay_.catch_up(&static_cast<Crossing&>(*t.session).chat);
    for (const std::vector<u8>& word : t.words) {  // (the hub's, for it alone, while it waited for its place)
        For f;
        std::memcpy(&f, word.data(), sizeof f);
        say_to(pi, static_cast<MailKind>(f.kind), std::span<const u8>(word).subspan(sizeof f));
    }
    for (HubWord& word : for_one_) {
        For f;
        if (word.bytes.size() < sizeof f) continue;
        std::memcpy(&f, word.bytes.data(), sizeof f);
        if (!(f.conn == t.conn)) continue;
        say_to(pi, static_cast<MailKind>(f.kind), std::span<const u8>(word.bytes).subspan(sizeof f));
        word.bytes.clear();  // (said: run_hub_words passes it by)
    }
    // (Copies: what one of them does may have this game say something, which is put into both lists.)
    std::vector<HubWord> missed;
    said_log_.each(t.hub_read + 1, t.said_at, [&](const HubWord& word, u32) { missed.push_back(word); });
    missed.insert(missed.end(), owed_.begin() + t.owed_from, owed_.begin() + t.owed_until);
    for (const HubWord& word : missed) say_to(pi, word.kind, word.bytes);
    chat_relay_.catch_up(nullptr);
    chat_to_[pi].catching_up = false;
    const ConnId conn = t.conn;
    if (UNLIKELY(!t.kicks.empty())) return kick(pi, t.kicks.front());  // (the hub wanted it out while it waited)
    if (t.closed || kept.left) {
        // Its connection closed on the way: it left the server, from here - saved where it arrived, and never
        // shown to its own client. The slot is this game's to give back.
        LOG_INFO("%s left", players_[pi].name.c_str());
        remove_player(pi);
        post(conn.reactor, {conn.slot, conn.gen, OutKind::Release, 0, nullptr});
        return;
    }
    if (t.strays.full || kept.full) {
        // It sent more than is kept for one who is on its way (Strays): closed. Its Leave follows, and takes the player
        // out.
        post(conn.reactor, {conn.slot, conn.gen, OutKind::SendClose, 0, nullptr});
    }
}

// The tab list is the server's, and a client keeps it through a change of dimension. What this one's has is
// what the game it left had told it (Traveller::tab); what it is to have is this game's roster. They are the
// same but for who came, went or changed its game mode in the loop it was on its way - in a dimension whose
// word the other game had not read when it left: told here, to it alone, as PlayerList tells it.
void Game::tell_tab(u32 pi, const Traveller& t) {
    const u32 seats = s_.seats();
    std::vector<const Traveller::Listed*> listed(seats, nullptr);  // (once a crossing: not a tick's)
    for (const Traveller::Listed& l : t.tab)
        if (l.seat < seats) listed[l.seat] = &l;
    for (u32 seat = 0; seat < seats; ++seat) {
        const Traveller::Listed* had = listed[seat];
        const u32 q = ents_.by_slot(seat);
        const Roster::Row* row = others_.row(seat);
        const bool own = q != kNone && q < players_.size();
        if (!had && !own && !row) continue;
        const Uuid uuid = own ? players_[q].uuid : row ? row->uuid : Uuid{};
        const u8 mode = own ? static_cast<u8>(players_[q].mode) : row ? row->mode : 0;
        const bool is = own || row;
        if (had && (!is || !(had->uuid == uuid))) send(pi, cb::PlayerInfoRemove{had->uuid});
        if (is && (!had || !(had->uuid == uuid))) {
            const cb::PlayerInfoEntry entry{
                own ? std::span<const u8>(players_[q].profile_wire) : std::span<const u8>(row->profile), mode, true,
                own ? players_[q].latency_ms : row->latency_ms};
            send(pi, cb::PlayerInfoAdd{{&entry, 1}});
        } else if (is && had->mode != mode) {
            send(pi, cb::PlayerInfoGameMode{uuid, mode});
        }
        if (!is) continue;
        const std::span<const u8> chat = !own                       ? std::span<const u8>(row->chat_session)
                                         : players_[q].chat_session ? players_[q].chat_session->told()
                                                                    : std::span<const u8>();
        const Uuid knows = had && had->uuid == uuid ? had->chat_session : Uuid{};
        if (UNLIKELY(!(chat::session_id(chat) == knows))) tell_chat_session(pi, uuid, chat);
    }
}

}  // namespace server
