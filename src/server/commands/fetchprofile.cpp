// SPDX-License-Identifier: GPL-3.0-or-later
// /fetchprofile: FetchProfileCommand (26.3). The profile of a player - by a name, by a UUID: Mojang's (server/profiles.hpp),
// told when it is there - or of who stands there, told at once: as what can be clicked to have it, its head, its likeness.
#include "server/commands/assorted.hpp"
#include "server/commands/lists.hpp"

#include "nbt/snbt.hpp"
#include "text/component.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// ResolvableProfile.CODEC's: of a whole one {id, name, properties}, of one that says nothing nothing.
void put_profile(nbt::Writer& w, const FullProfile* p) {
    if (!p) return;
    const i32 id[4] = {static_cast<i32>(p->uuid.hi >> 32), static_cast<i32>(p->uuid.hi), static_cast<i32>(p->uuid.lo >> 32),
                       static_cast<i32>(p->uuid.lo)};
    w.put_int_array("id", id);
    w.put_string("name", p->name);
    if (p->props.empty()) return;
    w.begin_list("properties", nbt::kCompound, static_cast<u32>(p->props.size()));
    for (const Property& prop : p->props) {
        w.put_string("name", prop.name);
        w.put_string("value", prop.value);
        if (!prop.signature.empty()) w.put_string("signature", prop.signature);
        w.end_compound();
    }
}

// Tag.toString
bool as_snbt(const base::ByteBuf& tag, std::string& out) {
    nbt::Doc doc;
    if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
    nbt::print_snbt(doc.root(), out);
    return true;
}

// reportResolvedProfile: `key`.success of `argument`, and what can be done with the profile (null: one that says nothing).
// False: it is none that a stack or a text could have (a value of more than 32767 letters...), and `out` says that.
bool report(std::string_view key, Text argument, const FullProfile* profile, Text& out) {
    base::ByteBuf tag, head;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    put_profile(w, profile);
    w.end_compound();
    std::string of_profile, of_head;
    // "Component.object(new PlayerSprite(profile, true))"
    base::ByteBuf loose;
    nbt::Writer l(loose);
    l.root(nbt::kCompound);
    l.begin_compound("player");
    put_profile(l, profile);
    l.end_compound();
    l.end_compound();
    nbt::Doc doc;
    if (!as_snbt(tag, of_profile) ||
        doc.parse({loose.data, loose.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        text::transcode(doc.root(), head) != text::Result::kOk || !as_snbt(head, of_head)) {
        out = tr("commands.fetchprofile.failed_to_serialize").arg("It is no profile that this server can write");
        return false;
    }
    std::vector<Text> ways;
    ways.push_back(tr("commands.fetchprofile.copy_component").copy_to_clipboard(of_profile));
    ways.push_back(
        tr("commands.fetchprofile.give_item").run_command("give @s minecraft:player_head[profile=" + of_profile + "]"));
    ways.push_back(tr("commands.fetchprofile.summon_mannequin")
                       .run_command("summon minecraft:mannequin ~ ~ ~ {profile:" + of_profile + "}"));
    ways.push_back(tr("commands.fetchprofile.copy_text")
                       .arg(Text::encoded({head.data, head.len}).color(Color::kWhite))
                       .copy_to_clipboard(of_head));
    for (Text& way : ways) way = tr("chat.square_brackets").arg(std::move(way.color(Color::kGreen)));
    out = tr(std::string(key) + ".success").arg(std::move(argument)).arg(format_list(std::move(ways), Text::literal(" ")));
    return true;
}

// proto::put_profile_wire's bytes
bool read_profile(std::span<const u8> bytes, FullProfile& out) {
    proto::Reader r(bytes);
    out.uuid = r.uuid();
    out.name = r.str(16 * 4);
    const u32 n = r.varint();
    for (u32 i = 0; i < n && r.ok; ++i) {
        Property& p = out.props.emplace_back();
        p.name = r.str(32767 * 4);
        p.value = r.str(32767 * 4);
        if (r.u8v()) p.signature = r.str(32767 * 4);
    }
    return r.done();
}

}  // namespace

// resolveName, resolveId: "return 1", whatever comes of it.
i32 Game::Assorted::fetch_profile(Invocation& in) {
    Game& g = in.game;
    Question q;
    Profiles& profiles = g.shared_.profiles();
    if (const cmd::Value* id = in.value("id")) {
        q.key = "commands.fetchprofile.id";
        q.argument = text::uuid_string(id->uuid);
        q.number = profiles.ask(id->uuid);
    } else {
        q.key = "commands.fetchprofile.name";
        q.argument = in.value("name")->text;
        q.number = profiles.ask(q.argument);
    }
    if (q.number == 0) return in.fail(Text::literal("Too many profiles are asked for already: this one is not"));
    q.source = in.source;
    q.who = told(g, in.source);
    q.line = in.input;
    waits(g).questions.push_back(std::move(q));
    return 1;
}

void Game::Assorted::answer_question(Game& g, const Question& q, const FullProfile* found) {
    Text text;
    bool success = false;
    if (found)
        success = report(q.key, Text::literal(q.argument), found, text);
    else
        text = tr(std::string(q.key) + ".failure").arg(Text::literal(q.argument));
    answer(g, q.source, q.who, text, success, false);
}

// printForEntity: an Avatar - a player, whose profile it is that it came with, or a mannequin, whose is none (Mannequin's
// DEFAULT_PROFILE: this server knows no other of one).
i32 Game::Assorted::fetch_profile_of(Invocation& in, const cmd::Named& who) {
    Game& g = in.game;
    if (!who.player && who.type != proto::entity_type::kMannequin)
        return in.fail(tr("commands.fetchprofile.no_profile").arg(Text::encoded(who.shown)));
    FullProfile profile;
    if (who.player) {
        const u32 row = g.ents_.find(who.uuid);
        const Roster::Row* const away = row < g.players_.size() ? nullptr : g.others_.who(who.uuid);
        const std::span<const u8> bytes = row < g.players_.size() ? std::span<const u8>(g.players_[row].profile_wire)
                                          : away                  ? std::span<const u8>(away->profile)
                                                                  : std::span<const u8>();
        if (!read_profile(bytes, profile)) return in.fail(tr("argument.entity.notfound.entity"));  // (it has just left)
    }
    Text text;
    if (!report("commands.fetchprofile.entity", Text::encoded(who.shown), who.player ? &profile : nullptr, text))
        return in.fail(text);
    in.success(text, false);
    return 1;
}

}  // namespace server
