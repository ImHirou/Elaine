// SPDX-License-Identifier: GPL-3.0-or-later
// The command tree: Brigadier's CommandDispatcher (parse, the choice between readings, the
// usage lines), its StringReader and argument types, and vanilla's Commands.finishParsing and
// ClientboundCommandsPacket around them. Read from brigadier-1.3.11.jar and the 26.4 server jar.
#include "server/commands/command.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <deque>
#include <limits>

#include <cmath>

#include "base/log.hpp"
#include "entity/attributes.hpp"
#include "item/dialog.hpp"
#include "item/recipe_tables.hpp"
#include "item/slot_range.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "proto/wire.hpp"
#include "server/clock.hpp"
#include "server/game_mode.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_validation.hpp"
#include "server/packs/library.hpp"
#include "server/records/advancement_set.hpp"
#include "server/records/recipe_book.hpp"
#include "server/records/scoreboard.hpp"
#include "server/save/particle_tags.hpp"
#include "server/tests/registry.hpp"
#include "text/component.hpp"
#include "world/poi.hpp"
#include "worldgen/names.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::cmd {

using text::Text;
namespace argument = proto::gen::command::argument;
namespace suggestion = proto::gen::command::suggestion;
namespace damage = proto::gen::damage;

namespace {

constexpr u32 kMessageMaxChars = 256;  // MessageArgument.Message.parseText: what a message may be long

// ---------------------------------------------------------------------------- StringReader

struct Reader {
    std::string_view s;
    u32 at;
    bool can_read(u32 n = 1) const { return at + n <= s.size(); }
    char peek() const { return s[at]; }
    std::string_view rest() const { return s.substr(at); }
};

Error error_at(const Reader& r, Text message) { return {std::move(message), static_cast<i32>(r.at)}; }

bool allowed_number(char c) { return (c >= '0' && c <= '9') || c == '.' || c == '-'; }
bool allowed_unquoted(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.' ||
           c == '+';
}

std::string_view read_number_text(Reader& r) {
    const u32 start = r.at;
    while (r.can_read() && allowed_number(r.peek())) ++r.at;
    return r.s.substr(start, r.at - start);
}
// What Double.parseDouble takes of the characters a number may be written with: an optional
// sign, digits with at most one point among them.
bool plain_decimal(std::string_view t) {
    usize i = t.starts_with('-') ? 1 : 0;
    usize digits = 0, points = 0;
    for (; i < t.size(); ++i) {
        if (t[i] == '.')
            ++points;
        else if (t[i] >= '0' && t[i] <= '9')
            ++digits;
        else
            return false;
    }
    return digits > 0 && points <= 1;
}

// StringReader.readInt
bool read_int(Reader& r, i32& out, Error& err) {
    const u32 start = r.at;
    const std::string_view t = read_number_text(r);
    if (t.empty()) {
        err = error_at(r, Text::translatable("parsing.int.expected"));
        return false;
    }
    const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), out);  // Integer.parseInt: a sign, digits
    if (ec != std::errc() || end != t.data() + t.size()) {
        r.at = start;
        err = error_at(r, Text::translatable("parsing.int.invalid").arg(t));
        return false;
    }
    return true;
}
// StringReader.readDouble / readFloat
bool read_double(Reader& r, double& out, Error& err, bool as_float = false) {
    const u32 start = r.at;
    const std::string_view t = read_number_text(r);
    if (t.empty()) {
        err = error_at(r, Text::translatable(as_float ? "parsing.float.expected" : "parsing.double.expected"));
        return false;
    }
    if (!plain_decimal(t)) {
        r.at = start;
        err = error_at(r, Text::translatable(as_float ? "parsing.float.invalid" : "parsing.double.invalid").arg(t));
        return false;
    }
    const std::string z(t);
    out = as_float ? static_cast<double>(std::strtof(z.c_str(), nullptr)) : std::strtod(z.c_str(), nullptr);
    return true;
}
std::string_view read_unquoted(Reader& r) {
    const u32 start = r.at;
    while (r.can_read() && allowed_unquoted(r.peek())) ++r.at;
    return r.s.substr(start, r.at - start);
}
// StringReader.readStringUntil
bool read_until(Reader& r, char terminator, std::string& out, Error& err) {
    bool escaped = false;
    while (r.can_read()) {
        const char c = r.s[r.at++];
        if (escaped) {
            if (c != terminator && c != '\\') {
                --r.at;
                err = error_at(r, Text::translatable("parsing.quote.escape").arg(std::string_view(&c, 1)));
                return false;
            }
            out += c;
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == terminator) {
            return true;
        } else {
            out += c;
        }
    }
    err = error_at(r, Text::translatable("parsing.quote.expected.end"));
    return false;
}
// StringReader.readString: a word, or a phrase in either kind of quotes.
bool read_string(Reader& r, std::string& out, Error& err) {
    out.clear();
    if (!r.can_read()) return true;
    const char next = r.peek();
    if (next == '"' || next == '\'') {
        ++r.at;
        return read_until(r, next, out, err);
    }
    out = read_unquoted(r);
    return true;
}

// Identifier.isAllowedInIdentifier
bool allowed_identifier(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || c == '/' || c == '.' || c == '-';
}
// Identifier.read: as far as the characters of an identifier go.
bool read_identifier(Reader& r, std::string& out, Error& err) {
    const u32 start = r.at;
    while (r.can_read() && allowed_identifier(r.peek())) ++r.at;
    proto::Identifier id;
    if (!proto::parse_identifier(r.s.substr(start, r.at - start), id)) {
        r.at = start;
        err = error_at(r, Text::translatable("argument.id.invalid"));
        return false;
    }
    out.assign(id.ns);
    out += ':';
    out += id.path;
    return true;
}

// ---------------------------------------------------------------------------- the syntax line

struct TypeName {
    std::string_view name;
    Type type;
};
constexpr TypeName kTypes[] = {
    {"bool", Type::kBool},
    {"int", Type::kInt},
    {"float", Type::kFloat},
    {"double", Type::kDouble},
    {"word", Type::kWord},
    {"string", Type::kString},
    {"greedy", Type::kGreedy},
    {"entity", Type::kEntity},
    {"entities", Type::kEntities},
    {"player", Type::kPlayer},
    {"players", Type::kPlayers},
    {"profile", Type::kProfile},
    {"block_pos", Type::kBlockPos},
    {"vec3", Type::kVec3},
    {"vec2", Type::kVec2},
    {"rotation", Type::kRotation},
    {"block_state", Type::kBlockState},
    {"block_predicate", Type::kBlockPredicate},
    {"item", Type::kItem},
    {"item_predicate", Type::kItemPredicate},
    {"identifier", Type::kIdentifier},
    {"sound", Type::kSound},
    {"summonable", Type::kSummonable},
    {"message", Type::kMessage},
    {"anchor", Type::kAnchor},
    {"time", Type::kTime},
    {"clock", Type::kClock},
    {"timeline", Type::kTimeline},
    {"time_marker", Type::kTimeMarker},
    {"nbt_compound", Type::kNbtCompound},
    {"nbt_tag", Type::kNbtTag},
    {"nbt_path", Type::kNbtPath},
    {"component", Type::kComponent},
    {"storage", Type::kStorage},
    {"gamemode", Type::kGamemode},
    {"swing_animation", Type::kSwingAnimation},
    {"attribute", Type::kAttribute},
    {"damage_type", Type::kDamageType},
    {"effect_or_tag", Type::kEffectOrTag},
    {"attribute_modifier", Type::kAttributeModifier},
    {"boss_bar", Type::kBossBar},
    {"structure", Type::kStructure},
    {"biome_or_tag", Type::kBiomeOrTag},
    {"poi_or_tag", Type::kPoiOrTag},
    {"dimension", Type::kDimension},
    {"slot_source", Type::kSlotSource},
    {"loot_modifier", Type::kLootModifier},
    {"objective", Type::kObjective},
    {"trigger_objective", Type::kTriggerObjective},
    {"criteria", Type::kCriteria},
    {"operation", Type::kOperation},
    {"display_slot", Type::kDisplaySlot},
    {"style", Type::kStyle},
    {"score_holder", Type::kScoreHolder},
    {"score_holders", Type::kScoreHolders},
    {"team", Type::kTeam},
    {"team_color", Type::kTeamColor},
    {"recipe", Type::kRecipe},
    {"advancement", Type::kAdvancement},
    {"criterion", Type::kCriterion},
    {"particle", Type::kParticle},
    {"dialog", Type::kDialog},
    {"post_effect", Type::kPostEffect},
    {"vec3_exact", Type::kVec3Exact},
    {"column_pos", Type::kColumnPos},
    {"biome", Type::kBiome},
    {"feature", Type::kFeature},
    {"structure_key", Type::kStructureKey},
    {"template_pool", Type::kTemplatePool},
    {"template", Type::kTemplate},
    {"template_rotation", Type::kTemplateRotation},
    {"template_mirror", Type::kTemplateMirror},
    {"function", Type::kFunction},
    {"int_range", Type::kIntRange},
    {"uuid", Type::kUuid},
    {"enchantment", Type::kEnchantment},
    {"stopwatch", Type::kStopwatch},
    {"loot_table", Type::kLootTable},
    {"loot_predicate", Type::kLootPredicate},
    {"int_provider", Type::kIntProvider},
    {"float_provider", Type::kFloatProvider},
    {"slot", Type::kSlot},
    {"hex_color", Type::kHexColor},
    {"float_range", Type::kFloatRange},
    {"swizzle", Type::kSwizzle},
    {"heightmap", Type::kHeightmap},
    {"tests", Type::kTests},
};

// The types that take bounds: the numbers, and a time its least.
bool numeric(Type t) { return t == Type::kInt || t == Type::kFloat || t == Type::kDouble || t == Type::kTime; }

// The types that say what they are checked in (ValidatableArgument.contextKeySet), and in what where the line does not say it.
std::string_view usual_context(Type t) {
    switch (t) {
        case Type::kLootTable: return "chest";
        case Type::kLootPredicate: return "command_predicate";
        case Type::kLootModifier: return "command_modifier";
        case Type::kSlotSource: return "command_slot_source";
        case Type::kIntProvider:
        case Type::kFloatProvider: return "command_compute_default";
        default: return {};
    }
}
// ...by its number in minecraft:context_key_set; kNone: there is none of that name.
u32 context_number(std::string_view name) {
    const auto& all = proto::gen::command::kContextKeySets;
    const auto* const at = std::find(std::begin(all), std::end(all), name);
    return at == std::end(all) ? kNone : static_cast<u32>(at - std::begin(all));
}

// What a node says of who completes it, beside its own type: nobody, by most of them; else a type of
// minecraft:command_suggestion_type (CustomSuggestion). (A structure, an advancement, an objective are asked for without the tree
// saying so: they are a registry's that the client lacks. Of a recipe it says so: RecipeCommand suggests those one can learn.)
u32 completed_by(Type t) {
    switch (t) {
        case Type::kSound: return suggestion::kAvailableSounds;
        case Type::kSummonable: return suggestion::kSummonableEntities;
        case Type::kPostEffect: return suggestion::kPostEffects;
        case Type::kStopwatch:
        case Type::kFunction:
        case Type::kTimeline:
        case Type::kTimeMarker:
        case Type::kStorage:
        case Type::kAttributeModifier:
        case Type::kBossBar:
        case Type::kCriterion:
        case Type::kRecipe:
        case Type::kTemplate:
        case Type::kTests:
        case Type::kTriggerObjective:
        case Type::kScoreHolder:
        case Type::kScoreHolders: return suggestion::kAskServer;  // (Registry::suggest answers)
        default: return kNone;
    }
}

// Math.round(double): the nearest long, a half upwards; what no long holds is the nearest that does.
i64 java_round(double v) {
    if (v != v) return 0;
    const double whole = std::floor(v), r = v - whole >= 0.5 ? whole + 1.0 : whole;
    return r <= -0x1p63 ? INT64_MIN : r >= 0x1p63 ? INT64_MAX : static_cast<i64>(r);
}

// Integer.parseInt(s, begin, end, 16), of a word that has no other characters than an unquoted string may have - so a sign is one
// of a number's here too: "-1+1F0" is three of them. False, with what the exception says: what stands there is none.
bool parse_hex(std::string_view s, i32& out, std::string& why) {
    usize at = 0;
    const bool negative = s[0] == '-';
    if (negative || s[0] == '+') ++at;
    out = 0;
    for (bool first = true; first || at < s.size(); ++at, first = false) {
        const char c = at < s.size() ? s[at] : ' ';
        const i32 digit = c >= '0' && c <= '9'   ? c - '0'
                          : c >= 'a' && c <= 'f' ? c - 'a' + 10
                          : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                 : -1;
        if (digit < 0) {  // NumberFormatException.forCharSequence
            why = "Error at index " + std::to_string(at) + " in: \"" + std::string(s) + "\"";
            return false;
        }
        out = out * 16 + digit;
    }
    if (negative) out = -out;
    return true;
}

// TimeArgument.UNITS: how many ticks a unit is; 0 for what is none.
i32 time_unit(std::string_view unit) { return unit == "d" ? 24000 : unit == "s" ? 20 : unit == "t" || unit.empty() ? 1 : 0; }

// SharedSuggestionProvider.matchesSubStr: `input` begins with `pattern`, or a part of it after a
// '.', '_' or '/' does.
bool matches_sub_str(std::string_view pattern, std::string_view input) {
    for (usize at = 0;;) {
        if (input.substr(at).starts_with(pattern)) return true;
        at = input.find_first_of("._/", at);
        if (at == std::string_view::npos) return false;
        ++at;
    }
}

std::string lower(std::string_view s) {  // toLowerCase(Locale.ROOT), for what an identifier can be made of
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return out;
}

}  // namespace

i32 Invocation::which(std::string_view alternatives) const {
    for (i32 i = 0; !alternatives.empty(); ++i) {
        const usize bar = alternatives.find('|');
        if (has(alternatives.substr(0, bar))) return i;
        alternatives = bar == std::string_view::npos ? std::string_view() : alternatives.substr(bar + 1);
    }
    return -1;
}

Registry::Registry() { nodes_.emplace_back(); }

Registry::OwnKnownLoot::OwnKnownLoot(packs::Allowance* may) : its(std::make_unique<KnownLoot>(may)) {}
Registry::OwnKnownLoot::OwnKnownLoot(OwnKnownLoot&&) noexcept = default;
Registry::OwnKnownLoot& Registry::OwnKnownLoot::operator=(OwnKnownLoot&&) noexcept = default;
Registry::OwnKnownLoot::~OwnKnownLoot() = default;

void Registry::names_of(const std::shared_ptr<const packs::Library>* packs, packs::Allowance* may) {
    packs_ = packs;
    known_loot_ = OwnKnownLoot(may);
}

// The child of `parent` that is `like` (CommandNode.addChild: a node of that name is merged
// into), made if it is not there. (Looked for from the back: a line goes on where the line before it did, nearly always.)
u32 Registry::child(u32 parent, const Node& like, std::string& err) {
    for (usize i = nodes_[parent].children.size(); i-- > 0;) {
        const u32 c = nodes_[parent].children[i];
        const Node& n = nodes_[c];
        if (n.name != like.name) continue;
        if (n.kind != like.kind || (n.kind == Node::kArgument &&
                                    (n.type != like.type || n.context != like.context || n.bounded_min != like.bounded_min ||
                                     n.bounded_max != like.bounded_max || n.min != like.min || n.max != like.max))) {
            err = "'" + like.name + "' is already there as something else";
            return kNone;
        }
        return c;
    }
    const u32 id = static_cast<u32>(nodes_.size());
    nodes_.push_back(like);
    enter_child(parent, id);
    return id;
}

bool Registry::add(std::string_view syntax, Level level, Handler run, void* user, std::string& err) {
    std::vector<u32> current{0};
    const auto executable = [&]() {
        for (const u32 n : current) {
            if (n == 0) {
                err = "a command needs a name";
                return false;
            }
            if (nodes_[n].run && (nodes_[n].run != run || nodes_[n].user != user)) {
                err = "'" + nodes_[n].name + "' already runs another handler";
                return false;
            }
            nodes_[n].run = run;
            nodes_[n].user = user;
        }
        return true;
    };
    bool first = true;
    usize i = 0;
    std::vector<Node> wanted;
    std::vector<u32> next;
    while (true) {
        while (i < syntax.size() && syntax[i] == ' ') ++i;
        if (i == syntax.size()) break;
        usize end = syntax.find(' ', i);
        if (end == std::string_view::npos) end = syntax.size();
        std::string_view token = syntax.substr(i, end - i);
        i = end;
        while (token.starts_with('[')) {
            if (!executable()) return false;
            token.remove_prefix(1);
        }
        while (token.ends_with(']')) token.remove_suffix(1);
        u8 asks = kAll;  // "@2...": a requirement of the node's own (ArgumentBuilder.requires)
        if (token.size() > 2 && token[0] == '@' && token[1] >= '0' && token[1] <= '4') {
            asks = static_cast<u8>(token[1] - '0');
            token.remove_prefix(2);
        }
        if (token.empty()) continue;
        // A word that another line has brought already, as nearly every line begins with: gone along, and nothing made for it.
        if (current.size() == 1 && asks == kAll && token.find_first_of("<(|") == std::string_view::npos) {
            const std::vector<u32>& there = nodes_[current[0]].children;
            const auto found = std::find_if(there.rbegin(), there.rend(), [&](u32 c) { return nodes_[c].name == token; });
            if (found != there.rend() && nodes_[*found].kind == Node::kLiteral && (!first || nodes_[*found].level == level)) {
                current[0] = *found;
                first = false;
                continue;
            }
        }

        wanted.clear();
        if (token.starts_with('<') && token.ends_with('>')) {
            token = token.substr(1, token.size() - 2);
            const usize colon = token.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                err = "an argument is written <name:type>";
                return false;
            }
            Node n;
            n.kind = Node::kArgument;
            n.name = token.substr(0, colon);
            std::string_view type = token.substr(colon + 1), bounds;
            if (const usize equals = type.find('='); equals != std::string_view::npos) {
                for (std::string_view words = type.substr(equals + 1); !words.empty();) {
                    const usize bar = words.find('|');
                    n.offers.emplace_back(words.substr(0, bar));
                    words = bar == std::string_view::npos ? std::string_view() : words.substr(bar + 1);
                }
                type = type.substr(0, equals);
            }
            if (const usize paren = type.find('('); paren != std::string_view::npos && type.ends_with(')')) {
                bounds = type.substr(paren + 1, type.size() - paren - 2);
                type = type.substr(0, paren);
            }
            const auto known =
                std::find_if(std::begin(kTypes), std::end(kTypes), [&](const TypeName& t) { return t.name == type; });
            if (known == std::end(kTypes)) {
                err = "unknown argument type '" + std::string(type) + "'";
                return false;
            }
            n.type = known->type;
            if (const std::string_view usual = usual_context(n.type); !usual.empty()) {
                const u32 context = context_number(bounds.empty() ? usual : bounds);
                if (context == kNone) {
                    err = "nothing is checked in a '" + std::string(bounds) + "'";
                    return false;
                }
                n.context = static_cast<u8>(context);
            } else if (!bounds.empty()) {
                if (!numeric(n.type)) {
                    err = "only numbers take bounds";
                    return false;
                }
                const usize comma = bounds.find(',');
                const std::string lo(bounds.substr(0, comma));
                const std::string hi(comma == std::string_view::npos ? std::string_view() : bounds.substr(comma + 1));
                if (!lo.empty()) n.bounded_min = true, n.min = std::strtod(lo.c_str(), nullptr);
                if (!hi.empty()) n.bounded_max = true, n.max = std::strtod(hi.c_str(), nullptr);
            }
            wanted.push_back(std::move(n));
        } else {
            if (token.starts_with('(') && token.ends_with(')')) token = token.substr(1, token.size() - 2);
            while (!token.empty()) {
                const usize bar = token.find('|');
                Node n;
                n.kind = Node::kLiteral;
                n.name = token.substr(0, bar);
                if (n.name.empty()) {
                    err = "an empty word";
                    return false;
                }
                wanted.push_back(std::move(n));
                token = bar == std::string_view::npos ? std::string_view() : token.substr(bar + 1);
            }
        }
        if (first && (wanted.size() != 1 || wanted[0].kind != Node::kLiteral)) {
            err = "a command starts with its name";
            return false;
        }
        next.clear();
        for (const u32 parent : current) {
            for (Node& n : wanted) {
                n.level = first ? static_cast<u8>(level) : asks;
                const u32 c = child(parent, n, err);
                if (c == kNone) return false;
                if (first && nodes_[c].level != level) {  // (one that is new has this one)
                    err = "'" + n.name + "' is registered with another permission level";
                    return false;
                }
                if (!first && asks != kAll && nodes_[c].level != asks) {  // (it is there, and had none: it would stay anybody's)
                    err = "'" + n.name + "' is already there with another permission level";
                    return false;
                }
                next.push_back(c);
            }
        }
        current.swap(next);
        first = false;
    }
    if (!executable()) return false;
    ++version_;
    return true;
}

void Registry::add(std::string_view syntax, Level level, Handler run, void* user) {
    std::string err;
    if (!add(syntax, level, run, user, err)) {
        LOG_ERROR("command '%.*s': %s", static_cast<int>(syntax.size()), syntax.data(), err.c_str());
        std::abort();
    }
}

bool Registry::alias(std::string_view name, std::string_view target, Level level) {
    u32 to = kNone;
    for (const u32 c : nodes_[0].children) {
        if (nodes_[c].name == name) return false;
        if (nodes_[c].name == target) to = c;
    }
    if (to == kNone) return false;
    Node n;
    n.kind = Node::kLiteral;
    n.name = name;
    n.level = level;
    n.redirect = to;
    nodes_.push_back(std::move(n));
    enter_child(0, static_cast<u32>(nodes_.size() - 1));
    ++version_;
    return true;
}

u32 Registry::find(std::string_view path) const {
    u32 node = 0;
    while (!path.empty()) {
        const usize space = path.find(' ');
        std::string_view word = path.substr(0, space);
        path = space == std::string_view::npos ? std::string_view() : path.substr(space + 1);
        if (word.empty()) continue;
        if (word.size() > 2 && word[0] == '@') word.remove_prefix(2);  // "@3word": whose it is does not matter here
        if (word.starts_with('<') && word.ends_with('>')) {            // "<name:type>": the argument of that name
            word = word.substr(1, word.size() - 2);
            word = word.substr(0, word.find(':'));
        }
        u32 next = kNone;
        for (const u32 c : nodes_[node].children)
            if (nodes_[c].name == word) next = c;
        if (next == kNone) return kNone;
        node = next;
    }
    return node;
}

bool Registry::redirect(std::string_view path, Level level, std::string_view target, Onward how, Handler run, std::string& err) {
    const u32 to = find(target);
    if (to == kNone) {
        err = "there is no '" + std::string(target) + "' to go on at";
        return false;
    }
    if (path.find_first_of("[](|)") != std::string_view::npos) {
        err = "a line that redirects is one path";
        return false;
    }
    if (!add(path, level, run, nullptr, err)) return false;
    const u32 from = find(path);
    if (from == kNone || from == 0 || !nodes_[from].children.empty()) {
        err = "'" + std::string(path) + "' has more behind it: it cannot go on elsewhere";
        return false;
    }
    nodes_[from].redirect = to;
    nodes_[from].onward = how;
    ++version_;
    return true;
}

void Registry::redirect(std::string_view path, Level level, std::string_view target, Onward how, Handler run) {
    std::string err;
    if (!redirect(path, level, target, how, run, err)) {
        LOG_ERROR("command '%.*s': %s", static_cast<int>(path.size()), path.data(), err.c_str());
        std::abort();
    }
}

void Registry::end(std::string_view path, Level level, Stage what) {
    add(path, level, [](Invocation&) -> i32 { return 0; });
    const u32 at = find(path);
    DCHECK(at != kNone && at != 0);
    nodes_[at].onward.stage = what;
}

bool Registry::remove(std::string_view name) {
    std::vector<u32>& top = nodes_[0].children;
    const auto it = std::find_if(top.begin(), top.end(), [&](u32 c) { return nodes_[c].name == name; });
    if (it == top.end()) return false;
    const u32 gone = *it;
    std::erase_if(top, [&](u32 c) { return c == gone || nodes_[c].redirect == gone; });
    nodes_[0].heads.clear();
    for (const u32 c : top) nodes_[0].heads.push_back(head_of(nodes_[c].name));
    ++version_;
    return true;
}

// ---------------------------------------------------------------------------- reading a line

// ParseResults: how far a reading got - its CommandContextBuilder, where its reader stands,
// and what the children it tried last threw.
struct Registry::Reading {
    // What is named is held against the context it is named for (ValidationWrapper.Provider.IMMEDIATE), and this is what all of
    // the line may ask of that. Null: it is only asked what could stand next (LAZY).
    LootLine* loot = nullptr;
    std::vector<Parsed::Step> steps;
    Handler run = nullptr;
    void* user = nullptr;
    u32 cursor = 0;
    u32 last_node = 0;
    u32 goes_on = kNone;  // it ends at a node that redirects, with more behind it: the node to go on at (read_on)
    std::vector<Error> errors;
};

// ParseContext.getOrCreateValidationWrapper, of what has a context.
bool Registry::validated(const Node& n, const Value& v, LootLine& line, Error& err) const {
    if (LIKELY(usual_context(n.type).empty())) return true;
    LootValidation check(loot_key::allowed(proto::gen::command::kContextKeySets[n.context]), packs_ ? packs_->get() : nullptr,
                         *known_loot_.its, line);
    if (v.table) check(*v.table);
    if (v.condition) check(*v.condition);
    if (v.modifier) check(*v.modifier);
    if (v.provider) check(*v.provider);
    if (v.slots) check(*v.slots);
    if (LIKELY(check.good())) return true;
    err = {Text::translatable("argument.resource.validation_failed"), -1};  // (create: no place)
    err.kind = Error::kNotValid;
    err.detail = check.why();
    return false;
}

// ArgumentCommandNode.parse -> the argument type's parse.
bool Registry::parse_argument(const Node& n, std::string_view line, u32& cursor, u8 level, Value& out, Error& err) const {
    Reader r{line, cursor};
    out.type = n.type;
    out.start = cursor;
    bool ok = true;
    switch (n.type) {
        case Type::kBool: {  // StringReader.readBoolean
            const u32 start = r.at;
            std::string word;
            if (!read_string(r, word, err)) return false;
            if (word.empty()) {
                err = error_at(r, Text::translatable("parsing.bool.expected"));
                return false;
            }
            if (word != "true" && word != "false") {
                r.at = start;
                err = error_at(r, Text::translatable("parsing.bool.invalid").arg(word));
                return false;
            }
            out.flag = word == "true";
            break;
        }
        case Type::kInt: {  // IntegerArgumentType.parse
            const u32 start = r.at;
            if (!read_int(r, out.integer, err)) return false;
            const i32 lo = static_cast<i32>(n.min), hi = static_cast<i32>(n.max);
            if (n.bounded_min && out.integer < lo) {
                r.at = start;
                err = error_at(r, Text::translatable("argument.integer.low").arg(lo).arg(out.integer));
                return false;
            }
            if (n.bounded_max && out.integer > hi) {
                r.at = start;
                err = error_at(r, Text::translatable("argument.integer.big").arg(hi).arg(out.integer));
                return false;
            }
            out.number = out.integer;
            break;
        }
        case Type::kFloat:
        case Type::kDouble: {  // FloatArgumentType / DoubleArgumentType.parse
            const bool f = n.type == Type::kFloat;
            const u32 start = r.at;
            if (!read_double(r, out.number, err, f)) return false;
            // "floatArg(min) = floatArg(min, Float.MAX_VALUE)", "floatArg() = floatArg(-Float.MAX_VALUE)": a number of so many
            // digits that it is infinite is too big, whatever ends were named. (A double's: Double.MAX_VALUE.)
            const double most = f ? static_cast<double>(std::numeric_limits<float>::max()) : std::numeric_limits<double>::max();
            const double least_of_it = n.bounded_min ? (f ? static_cast<double>(static_cast<float>(n.min)) : n.min) : -most;
            const double most_of_it = n.bounded_max ? (f ? static_cast<double>(static_cast<float>(n.max)) : n.max) : most;
            const bool low = out.number<least_of_it, big = out.number> most_of_it;
            if (low || big) {
                r.at = start;
                Text t = Text::translatable(f ? (low ? "argument.float.low" : "argument.float.big")
                                              : (low ? "argument.double.low" : "argument.double.big"));
                const double bound = low ? least_of_it : most_of_it;
                if (f)
                    t.arg(static_cast<float>(bound)).arg(static_cast<float>(out.number));
                else
                    t.arg(bound).arg(out.number);
                err = error_at(r, std::move(t));
                return false;
            }
            break;
        }
        case Type::kWord: out.text = read_unquoted(r); break;
        case Type::kString: ok = read_string(r, out.text, err); break;
        case Type::kCriterion:
        case Type::kGreedy:
            out.text = r.rest();
            r.at = static_cast<u32>(line.size());
            break;
        case Type::kMessage: {  // MessageArgument.Message.parseText
            const std::string_view rest = r.rest();
            if (const u32 length = proto::utf16_length(rest); length > kMessageMaxChars) {
                err = {Text::translatable("argument.message.too_long").arg(length).arg(kMessageMaxChars),
                       -1};  // (create: no place)
                return false;
            }
            out.text = rest;
            const u32 offset = r.at;
            r.at = static_cast<u32>(line.size());
            // EntitySelectorParser.allowSelectors(source): only who may use selectors has them
            // looked for. An '@' that is followed by no selector type is text; any other mistake
            // in a selector is the message's.
            for (u32 at = offset; level >= kGamemasters && at < line.size();) {
                if (line[at] != '@') {
                    ++at;
                    continue;
                }
                const u32 start = at;
                MessagePart part;
                Error why;
                if (parse_selector(line, at, Type::kEntities, true, part.selector, why)) {
                    part.start = start - offset;
                    part.end = at - offset;
                    out.parts.push_back(std::move(part));
                } else if (why.kind == Error::kNoSelectorType) {
                    at = start + 1;
                } else {
                    err = std::move(why);
                    return false;
                }
            }
            break;
        }
        case Type::kStorage:
            // Identifier.read takes what it finds of an identifier - nothing at all, too: the
            // identifier with an empty path. What follows is then missing its space.
            if (!r.can_read() || !((r.peek() >= 'a' && r.peek() <= 'z') || (r.peek() >= '0' && r.peek() <= '9') ||
                                   r.peek() == '_' || r.peek() == ':' || r.peek() == '/' || r.peek() == '.' || r.peek() == '-')) {
                out.text = "minecraft:";
                break;
            }
            [[fallthrough]];
        case Type::kIdentifier:
        case Type::kDimension:   // DimensionArgument.parse: "Identifier.read(reader)"
        case Type::kPostEffect:  // IdentifierArgument.parse
        case Type::kSound: ok = read_identifier(r, out.text, err); break;
        case Type::kNbtCompound:
        case Type::kNbtTag: ok = parse_nbt(line, r.at, n.type == Type::kNbtCompound, out.tag, err); break;
        case Type::kNbtPath: ok = parse_nbt_path(line, r.at, out.path, err); break;
        case Type::kSlotSource:
            ok = parse_slot_source(line, r.at, packs_ ? packs_->get() : nullptr, out.text, out.slots, err);
            break;
        case Type::kLootModifier:
        case Type::kLootTable:
        case Type::kLootPredicate:
        case Type::kIntProvider:
        case Type::kFloatProvider: ok = parse_loot(line, r.at, packs_ ? packs_->get() : nullptr, n.type, out, err); break;
        case Type::kSlot: ok = parse_slot(line, r.at, out.integer, err); break;
        case Type::kPoiOrTag: {  // ResourceOrTagArgument.parse over minecraft:point_of_interest_type: `integer` is the types
            out.flag = r.can_read() && r.peek() == '#';
            if (out.flag) ++r.at;
            if (!read_identifier(r, out.text, err)) return false;
            const std::optional<world::poi::Types> types = world::poi::types_named(out.text, out.flag);
            if (!types) {  // (told behind the name, a tag's too: the cursor vanilla then moves back is the reader's)
                err = error_at(r, Text::translatable(out.flag ? "argument.resource_tag.not_found" : "argument.resource.not_found")
                                      .arg(out.text)
                                      .arg("minecraft:point_of_interest_type"));
                return false;
            }
            out.integer = static_cast<i32>(*types);
            break;
        }
        case Type::kBiomeOrTag: {  // ResourceOrTagArgument.parse over minecraft:worldgen/biome (the cursor: as above)
            out.flag = r.can_read() && r.peek() == '#';
            if (out.flag) ++r.at;
            if (!read_identifier(r, out.text, err)) return false;
            if (std::vector<u16> members; out.flag ? !tag_members("minecraft:worldgen/biome", out.text, members)
                                                   : world::find_biome(out.text) == world::kNoId) {
                err = error_at(r, Text::translatable(out.flag ? "argument.resource_tag.not_found" : "argument.resource.not_found")
                                      .arg(out.text)
                                      .arg("minecraft:worldgen/biome"));
                return false;
            }
            break;
        }
        case Type::kBiome: {  // ResourceArgument.parse over minecraft:worldgen/biome
            if (!read_identifier(r, out.text, err)) return false;
            const u32 id = world::find_biome(out.text);
            if (id == world::kNoId) {
                err =
                    error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg("minecraft:worldgen/biome"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kFeature: ok = parse_feature(line, r.at, out.text, out.integer, err); break;
        case Type::kTemplateRotation:
        case Type::kTemplateMirror: {  // StringRepresentableArgument.parse: the error behind the word
            out.text = read_unquoted(r);
            const std::span<const std::string_view> names = n.type == Type::kTemplateRotation
                                                                ? std::span<const std::string_view>(kTemplateRotations)
                                                                : std::span<const std::string_view>(kTemplateMirrors);
            const usize at = static_cast<usize>(std::find(names.begin(), names.end(), out.text) - names.begin());
            if (at == names.size()) {
                err = error_at(r, Text::translatable("argument.enum.invalid").arg(out.text));
                return false;
            }
            out.integer = static_cast<i32>(at);
            break;
        }
        case Type::kFunction: {  // FunctionArgument.parse: "#" and a tag's name, or a name
            // (A tag's name that is no identifier: the error stands behind the '#', where Identifier.read
            // made it - the cursor vanilla then moves back is the reader's, not the error's.)
            out.flag = r.can_read() && r.peek() == '#';
            if (out.flag) ++r.at;
            ok = read_identifier(r, out.text, err);
            break;
        }
        case Type::kStructure: {  // ResourceOrTagArgument.parse over minecraft:worldgen/structure (the cursor: as a biome's)
            out.flag = r.can_read() && r.peek() == '#';
            if (out.flag) ++r.at;
            if (!read_identifier(r, out.text, err)) return false;
            if (std::vector<u16> members; out.flag ? !tag_members("minecraft:worldgen/structure", out.text, members)
                                                   : worldgen::find_structure(out.text) == ~0u) {
                err = error_at(r, Text::translatable(out.flag ? "argument.resource_tag.not_found" : "argument.resource.not_found")
                                      .arg(out.text)
                                      .arg("minecraft:worldgen/structure"));
                return false;
            }
            break;
        }
        // ResourceArgument.parse over the registries that a `/reload` reads - those of the packs whose names this reads, which
        // need not be this thread's yet (server/packs/read/functions.cpp) - and over two of the ground's.
        case Type::kAdvancement:
        case Type::kRecipe:
        case Type::kStructureKey:
        case Type::kTemplatePool: {
            if (!read_identifier(r, out.text, err)) return false;
            const packs::Library* const packs = packs_ ? packs_->get() : nullptr;
            bool there = false;
            std::string_view registry;
            if (n.type == Type::kAdvancement) {
                registry = "minecraft:advancement";
                proto::Identifier id;
                there = proto::parse_identifier(out.text, id) &&
                        advancement::find(packs && packs->advancements ? packs->advancements->tables : advancement::tables(),
                                          id) != advancement::kNone;
            } else if (n.type == Type::kRecipe) {  // (one that nobody can learn is there: getLearnableRecipe says that of it)
                registry = "minecraft:recipe";
                const item::Recipes& all = packs && packs->recipes ? *packs->recipes : item::recipes();
                there = static_cast<RecipeNumber>(item::recipe_names(all).find(all, out.text)) != kNoRecipe;
            } else if (n.type == Type::kStructureKey) {
                registry = "minecraft:worldgen/structure";
                there = worldgen::find_structure(out.text) != ~0u;
            } else {
                registry = "minecraft:worldgen/template_pool";
                there = worldgen::find_pool(out.text) != ~0u;
            }
            if (!there) {
                err = error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg(registry));
                return false;
            }
            break;
        }
        case Type::kComponent: {  // ComponentArgument: a tag, then ComponentSerialization.CODEC over it
            const u32 start = r.at;
            std::vector<u8> tag;
            if (!parse_nbt(line, r.at, false, tag, err)) return false;
            nbt::Doc doc;
            base::ByteBuf encoded;
            const text::Result made = doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone
                                          ? text::Result::kInvalid
                                          : text::transcode(doc.root(), encoded);
            if (made != text::Result::kOk) {
                // Vanilla names what the codec missed, in DataFixerUpper's words; those are not
                // ours to repeat. A component this server does not read is said to be that.
                r.at = start;
                err = error_at(r, Text::translatable("argument.component.invalid")
                                      .arg(made == text::Result::kUnsupported ? "Not a text component this server reads yet"
                                                                              : "Not a valid text component"));
                return false;
            }
            out.tag.assign(encoded.data, encoded.data + encoded.len);
            // Whom it speaks of: of each selector in it - of a score's holder, of whom it names, of whose data it shows - whom
            // that names is asked as of a message's. (ScoreContents: "Codec.either(EntitySelector.COMPILABLE_CODEC,
            // Codec.STRING)" - one that has nothing behind it, and any other string is a name.)
            if (UNLIKELY(text::needs_resolving(out.tag))) {
                base::ByteBuf ignored;
                text::resolve(
                    doc.root(),
                    [&](const text::Hole& hole, base::ByteBuf& instead) {
                        static constexpr u8 kNothing[] = {nbt::kString, 0, 0};
                        instead.append(kNothing, sizeof kNothing);
                        const bool data = hole.kind == text::Hole::kData;
                        if (data && hole.source != text::Hole::kEntity) return;
                        const std::string& of = data ? hole.where : hole.of;
                        if (hole.kind == text::Hole::kScore && !of.starts_with('@')) return;
                        MessagePart part;
                        Error none;
                        u32 at = 0;
                        if (parse_selector(of, at, Type::kEntities, true, part.selector, none) && at == of.size()) {
                            part.text = of;
                            part.tag = data;
                            out.parts.push_back(std::move(part));
                        }
                    },
                    ignored);
            }
            break;
        }
        case Type::kStyle: {  // StyleArgument: a tag, then Style.Serializer.CODEC over it - as a component is read
            const u32 start = r.at;
            std::vector<u8> tag;
            if (!parse_nbt(line, r.at, false, tag, err)) return false;
            nbt::Doc doc;
            base::ByteBuf encoded;
            const text::Result made = doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone
                                          ? text::Result::kInvalid
                                          : text::transcode_style(doc.root(), encoded);
            if (made != text::Result::kOk) {
                r.at = start;
                err = error_at(
                    r, Text::translatable("argument.style.invalid")
                           .arg(made == text::Result::kUnsupported ? "Not a style this server reads yet" : "Not a valid style"));
                return false;
            }
            out.tag.assign(encoded.data, encoded.data + encoded.len);
            break;
        }
        case Type::kObjective:
        case Type::kTriggerObjective: out.text = read_unquoted(r); break;  // ObjectiveArgument.parse: "readUnquotedString"
        case Type::kCriteria: {  // ObjectiveCriteriaArgument.parse: up to the next space
            const u32 start = r.at;
            while (r.can_read() && r.peek() != ' ') ++r.at;
            out.text = line.substr(start, r.at - start);
            criterion::Id id;
            std::string why;
            if (!criterion::by_name(out.text, id, &why)) {
                if (!why.empty()) {  // (an IdentifierException, which nobody catches but ArgumentCommandNode.parse)
                    err = error_at(r, Text::translatable("command.exception").arg(why));
                    return false;
                }
                r.at = start;
                err = error_at(r, Text::translatable("argument.criteria.invalid").arg(out.text));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kOperation: {  // OperationArgument.parse
            if (!r.can_read()) {
                err = error_at(r, Text::translatable("arguments.operation.invalid"));
                return false;
            }
            const u32 start = r.at;
            while (r.can_read() && r.peek() != ' ') ++r.at;
            const auto found = std::find(std::begin(kOperations), std::end(kOperations), line.substr(start, r.at - start));
            if (found == std::end(kOperations)) {  // (getSimpleOperation: "create()", no place)
                err = {Text::translatable("arguments.operation.invalid"), -1};
                return false;
            }
            out.integer = static_cast<i32>(found - std::begin(kOperations));
            break;
        }
        case Type::kDisplaySlot: {  // ScoreboardSlotArgument.parse: the error behind the word
            const std::string_view name = read_unquoted(r);
            const auto found = std::find(std::begin(display_slot::kNames), std::end(display_slot::kNames), name);
            if (found == std::end(display_slot::kNames)) {
                err = error_at(r, Text::translatable("argument.scoreboardDisplaySlot.invalid").arg(name));
                return false;
            }
            out.integer = static_cast<i32>(found - std::begin(display_slot::kNames));
            break;
        }
        case Type::kScoreHolder:
        case Type::kScoreHolders:
            ok =
                parse_score_holder(line, r.at, n.type == Type::kScoreHolders, level >= kGamemasters, out.text, out.selector, err);
            break;
        case Type::kSummonable: {  // ResourceArgument.parse over minecraft:entity_type
            if (!read_identifier(r, out.text, err)) return false;
            const u32 type = world::find_entity_type(out.text);
            if (type == world::kNoId) {  // (the cursor stays behind the name: vanilla does not put it back)
                err = error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg("minecraft:entity_type"));
                return false;
            }
            out.integer = static_cast<i32>(type);
            break;
        }
        case Type::kTime: {  // TimeArgument.parse: a double, a unit, and the ticks they come to, as a long
            double value = 0;
            if (!read_double(r, value, err)) return false;
            const i32 factor = time_unit(read_unquoted(r));
            if (factor == 0) {  // (createWithContext: the cursor stays behind the unit)
                err = error_at(r, Text::translatable("argument.time.invalid_unit"));
                return false;
            }
            const i64 ticks = java_round(value * static_cast<double>(factor));
            const i32 least = n.bounded_min ? static_cast<i32>(n.min) : 0,
                      most = n.bounded_max ? static_cast<i32>(n.max) : INT32_MAX;
            if (ticks < least || ticks > most) {
                const bool low = ticks < least;
                err =
                    error_at(r, Text::translatable(low ? "argument.time.tick_count_too_low" : "argument.time.tick_count_too_high")
                                    .arg(low ? least : most)
                                    .arg_long(ticks));
                return false;
            }
            out.integer = static_cast<i32>(ticks);
            break;
        }
        case Type::kClock:
        case Type::kTimeline: {  // ResourceArgument.parse over minecraft:world_clock / minecraft:timeline
            if (!read_identifier(r, out.text, err)) return false;
            const bool clock = n.type == Type::kClock;
            const u32 id = clock ? find_clock(out.text) : find_timeline(out.text);
            if (id == kNone) {
                err = error_at(r, Text::translatable("argument.resource.not_found")
                                      .arg(out.text)
                                      .arg(clock ? "minecraft:world_clock" : "minecraft:timeline"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kAttributeModifier:
        case Type::kStopwatch:
        case Type::kBossBar:
        case Type::kTemplate:
        case Type::kTimeMarker: ok = read_identifier(r, out.text, err); break;
        case Type::kAttribute: {  // ResourceArgument.parse over minecraft:attribute
            if (!read_identifier(r, out.text, err)) return false;
            const u32 id = entity::find_attribute(out.text);
            if (id == entity::attr::kCount) {  // (the cursor stays behind the name)
                err = error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg("minecraft:attribute"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kDamageType: {  // ResourceArgument.parse over minecraft:damage_type
            if (!read_identifier(r, out.text, err)) return false;
            const u32 id = proto::reg::find(proto::reg::registries[proto::reg::damage_type::kRegistry], out.text);
            if (id == proto::reg::kGone) {
                err = error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg("minecraft:damage_type"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kEffectOrTag: {  // ResourceOrTagArgument.parse over minecraft:mob_effect (the cursor: as a biome's)
            out.flag = r.can_read() && r.peek() == '#';
            if (out.flag) ++r.at;
            if (!read_identifier(r, out.text, err)) return false;
            u32 id = 0;
            if (!out.flag)
                while (id < proto::gen::effect::kCount && proto::gen::effect::kInfo[id].name != out.text) ++id;
            if (std::vector<u16> members;
                out.flag ? !tag_members("minecraft:mob_effect", out.text, members) : id == proto::gen::effect::kCount) {
                err = error_at(r, Text::translatable(out.flag ? "argument.resource_tag.not_found" : "argument.resource.not_found")
                                      .arg(out.text)
                                      .arg("minecraft:mob_effect"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kEnchantment: {  // ResourceArgument.parse over minecraft:enchantment
            if (!read_identifier(r, out.text, err)) return false;
            const u32 id = proto::reg::find(proto::reg::registries[proto::reg::enchantment::kRegistry], out.text);
            if (id == proto::reg::kGone) {
                err = error_at(r, Text::translatable("argument.resource.not_found").arg(out.text).arg("minecraft:enchantment"));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kIntRange: ok = parse_int_range(line, r.at, out.range, err); break;
        case Type::kFloatRange: ok = parse_float_range(line, r.at, out.range, err); break;
        case Type::kSwizzle: {  // SwizzleArgument.parse: the error stands behind the letter that is none, or that came before
            out.integer = 0;
            while (r.can_read() && r.peek() != ' ') {
                const char letter = r.s[r.at++];
                const i32 bit = letter >= 'x' && letter <= 'z' ? 1 << (letter - 'x') : 0;
                if (bit == 0 || (out.integer & bit)) {
                    err = error_at(r, Text::translatable("arguments.swizzle.invalid"));
                    return false;
                }
                out.integer |= bit;
            }
            break;
        }
        case Type::kTests: {  // ResourceSelectorArgument.parse: whether there is one is asked when the line runs
            const u32 from = r.at;
            while (r.can_read() && (allowed_identifier(r.peek()) || r.peek() == '*' || r.peek() == '?')) ++r.at;
            out.text = std::string(r.s.substr(from, r.at - from));
            if (out.text.find(':') == std::string::npos) out.text.insert(0, "minecraft:");
            break;
        }
        case Type::kHeightmap: {  // StringRepresentableArgument.parse: the error stands behind the word
            const std::string_view name = read_unquoted(r);
            const auto at = std::find(std::begin(kHeightmaps), std::end(kHeightmaps), name);
            if (at == std::end(kHeightmaps)) {
                err = error_at(r, Text::translatable("argument.enum.invalid").arg(name));
                return false;
            }
            out.integer = static_cast<i32>(at - std::begin(kHeightmaps));
            break;
        }
        case Type::kUuid: ok = parse_uuid_argument(line, r.at, out.uuid, err); break;
        case Type::kGamemode: {  // GameModeArgument.parse: the error stands behind the word
            const std::string_view name = read_unquoted(r);
            GameType mode;
            if (!game_type_by_name(name, mode)) {
                err = error_at(r, Text::translatable("argument.gamemode.invalid").arg(name));
                return false;
            }
            out.integer = static_cast<i32>(mode);
            break;
        }
        case Type::kTeam: out.text = read_unquoted(r); break;  // TeamArgument.parse
        case Type::kTeamColor: {                               // TeamColorArgument.parse: the error behind the word
            out.text = read_unquoted(r);
            const u32 id = static_cast<u32>(std::find(std::begin(kTeamColors), std::end(kTeamColors), out.text) - kTeamColors);
            if (id == std::size(kTeamColors)) {
                err = error_at(r, Text::translatable("argument.color.invalid").arg(out.text));
                return false;
            }
            out.integer = static_cast<i32>(id);
            break;
        }
        case Type::kHexColor: {  // HexColorArgument.parse: the error behind the word
            out.text = read_unquoted(r);
            const usize digits = out.text.size() / 3;
            if (out.text.size() != 3 && out.text.size() != 6) {
                err = error_at(r, Text::translatable("argument.hexcolor.invalid").arg(out.text));
                return false;
            }
            // "ARGB.color(Integer.parseInt(colorString, 0, 2, 16), ...)", or of three digits "duplicateDigit(...)", each * 17. A
            // NumberFormatException is caught by nobody but ArgumentCommandNode's caller: "Could not parse command".
            u32 color = 0xFF;
            for (usize at = 0; at < out.text.size(); at += digits) {
                i32 channel;
                std::string why;
                if (!parse_hex(std::string_view(out.text).substr(at, digits), channel, why)) {
                    err = error_at(r, Text::translatable("command.exception").arg(why));
                    return false;
                }
                color = color << 8 | (static_cast<u32>(digits == 1 ? channel * 17 : channel) & 0xFF);
            }
            out.integer = static_cast<i32>(color);
            break;
        }
        case Type::kSwingAnimation: {  // SwingAnimationArgument.parse: SwingAnimationType.byName, the error behind the word
            const std::string_view name = read_unquoted(r);
            namespace sa = proto::gen::swing_animation;
            // (byName knows all three, and all three are suggested - SwingAnimationArgument.VALUES; whack and stab alone
            // are its EXAMPLES.)
            const i32 type = name == "none"    ? static_cast<i32>(sa::kNone)
                             : name == "whack" ? static_cast<i32>(sa::kWhack)
                             : name == "stab"  ? static_cast<i32>(sa::kStab)
                                               : -1;
            if (type < 0) {
                err = error_at(r, Text::translatable("argument.swing_animation.invalid").arg(name));
                return false;
            }
            out.integer = type;
            break;
        }
        case Type::kAnchor: {  // EntityAnchorArgument.parse
            const u32 start = r.at;
            const std::string_view name = read_unquoted(r);
            if (name != "feet" && name != "eyes") {
                r.at = start;
                err = error_at(r, Text::translatable("argument.anchor.invalid").arg(name));
                return false;
            }
            out.text = name;
            out.flag = name == "eyes";
            break;
        }
        case Type::kBlockPos:
        case Type::kVec3:
        case Type::kVec3Exact:
        case Type::kVec2:
        case Type::kColumnPos:
        case Type::kRotation: ok = parse_coordinates(line, r.at, n.type, out.coords, err); break;
        case Type::kEntity:
        case Type::kEntities:
        case Type::kPlayer:
        case Type::kPlayers:
        case Type::kProfile:
            // Permissions.COMMANDS_ENTITY_SELECTORS: gamemasters and up may write '@'.
            ok = parse_selector(line, r.at, n.type, level >= kGamemasters, out.selector, err);
            break;
        case Type::kBlockState:
        case Type::kBlockPredicate: ok = parse_block(line, r.at, n.type == Type::kBlockPredicate, out.block, err); break;
        case Type::kItem:
        case Type::kItemPredicate: ok = parse_item(line, r.at, n.type == Type::kItemPredicate, out.item, err); break;
        case Type::kParticle: ok = parse_particle(line, r.at, out.integer, out.tag, err); break;
        case Type::kDialog: ok = parse_dialog(line, r.at, out.integer, out.tag, err); break;
    }
    if (!ok) return false;
    cursor = r.at;
    out.end = cursor;
    return true;
}

// CommandDispatcher.parseNodes
void Registry::parse_nodes(u32 node, std::string_view line, u32 cursor, u8 level, Reading&& so_far, Reading& out) const {
    const Node& parent = nodes_[node];
    // CommandNode.getRelevantNodes: a literal child spelled exactly like the next word is the
    // only candidate; otherwise the arguments are, in the order they were added.
    u32 word_end = cursor;
    while (word_end < line.size() && line[word_end] != ' ') ++word_end;
    const std::string_view word = line.substr(cursor, word_end - cursor);
    const u64 head = head_of(word);
    u32 literal = kNone;  // (no two children of one have the same name)
    for (usize i = 0; i < parent.heads.size() && literal == kNone; ++i)
        if (UNLIKELY(parent.heads[i] == head))
            if (const Node& n = nodes_[parent.children[i]]; n.kind == Node::kLiteral && n.name == word)
                literal = parent.children[i];
    const std::span<const u32> candidates = literal != kNone ? std::span<const u32>(&literal, 1) : parent.children;
    const auto tried = [&](u32 c) {
        const Node& n = nodes_[c];
        return (literal != kNone || n.kind == Node::kArgument) && n.level <= level;  // canUse
    };
    // (What was read so far is the last one's own that is tried - the only one, as a rule: a copy for each node of a line would
    // be the square of them, and a step is eight hundred bytes.)
    u32 first = kNone, last = kNone;
    for (const u32 c : candidates)
        if (tried(c)) first = first == kNone ? c : first, last = c;
    const bool alone = first == last;  // ...and what comes of that one is what comes of all

    std::vector<Error> errors;
    std::vector<Reading> potentials;
    for (const u32 c : candidates) {
        if (!tried(c)) continue;
        const Node& n = nodes_[c];
        u32 at = cursor;
        Error err;
        bool ok = true;
        Parsed::Step step{c, false, {}, cursor, cursor};
        if (n.kind == Node::kLiteral) {
            at = word_end;  // LiteralCommandNode.parse: the word, then a space or the end
        } else {
            step.has_value = true;
            ok = parse_argument(n, line, at, level, step.value, err) &&
                 (!so_far.loot || validated(n, step.value, *so_far.loot, err));
        }
        if (ok && at < line.size() && line[at] != ' ') {
            err = {Text::translatable("command.expected.separator"), static_cast<i32>(at)};
            ok = false;
        }
        if (!ok) {
            errors.push_back(std::move(err));
            continue;
        }
        step.end = at;
        Reading reading = c == last ? std::move(so_far) : Reading(so_far);
        reading.steps.push_back(std::move(step));
        reading.run = n.run;  // withCommand: also when the node has none
        reading.user = n.user;
        reading.last_node = c;
        reading.cursor = at;
        reading.errors.clear();
        if (at + (n.redirect == kNone ? 2u : 1u) <= line.size()) {
            ++at;  // the separator
            if (n.redirect != kNone) {
                // A new context under the node redirected to; its command is the one that counts. (Vanilla reads on in here, a
                // call inside of a call for each stage of the line. This one is ended, and gone on with by who asked: read_on.)
                reading.cursor = at;
                reading.goes_on = n.redirect;
                out = std::move(reading);
                return;
            }
            if (alone) return parse_nodes(c, line, at, level, std::move(reading), out);
            Reading deeper;
            parse_nodes(c, line, at, level, std::move(reading), deeper);
            potentials.push_back(std::move(deeper));
        } else {
            if (alone) return void(out = std::move(reading));
            potentials.push_back(std::move(reading));
        }
    }
    if (!potentials.empty()) {
        // (Of several the one is taken that comes further, so each is read to its end. No line of the server's own has that.)
        if (UNLIKELY(potentials.size() > 1))
            for (Reading& p : potentials) read_on(line, level, p);
        // The reading that used the whole line comes first, then one without errors; otherwise
        // the first that was tried.
        std::stable_sort(potentials.begin(), potentials.end(), [&](const Reading& a, const Reading& b) {
            const bool a_rest = a.cursor < line.size(), b_rest = b.cursor < line.size();
            if (a_rest != b_rest) return !a_rest;
            return a.errors.empty() && !b.errors.empty();
        });
        out = std::move(potentials[0]);
        return;
    }
    out = std::move(so_far);
    out.cursor = cursor;
    out.errors = std::move(errors);
}

// ...and on: one context behind the other, each from the node that the one before it goes on at. Whether it can be run, and what
// is wrong with it, is the last one's to say; `last_node` stays where the first ended (ParseResults.getContext().getNodes()).
void Registry::read_on(std::string_view line, u8 level, Reading& r) const {
    for (u32 stages = 1; r.goes_on != kNone; ++stages) {
        const u32 from = std::exchange(r.goes_on, kNone);
        if (stages > kMostStages) {
            r.run = nullptr;
            r.errors.clear();
            r.errors.push_back({Text::literal("This line has more parts than this server reads"), -1});
            return;
        }
        Reading begin, next;
        begin.loot = r.loot;
        begin.cursor = r.cursor;
        begin.steps.reserve(4);
        parse_nodes(from, line, r.cursor, level, std::move(begin), next);
        r.steps.insert(r.steps.end(), std::make_move_iterator(next.steps.begin()), std::make_move_iterator(next.steps.end()));
        r.run = next.run;
        r.user = next.user;
        r.cursor = next.cursor;
        r.goes_on = next.goes_on;
        r.errors = std::move(next.errors);
    }
}

void Registry::parse(std::string_view line, u8 level, Parsed& out) const {
    LootLine loot;
    Reading start, got;
    start.loot = &loot;
    start.steps.reserve(8);  // (a list that grows moves what it has, and a step is eight hundred bytes)
    parse_nodes(0, line, 0, level, std::move(start), got);
    read_on(line, level, got);
    out.steps = std::move(got.steps);
    out.any = !out.steps.empty();
    out.last_node = got.last_node;
    out.run = nullptr;
    out.user = got.user;
    // Commands.getParseException: something is left unread.
    if (got.cursor < line.size()) {
        if (got.errors.size() == 1)
            out.error = std::move(got.errors[0]);
        else
            out.error = {Text::translatable(out.any ? "command.unknown.argument" : "command.unknown.command"),
                         static_cast<i32>(got.cursor)};
        return;
    }
    // ContextChain.tryFlatten: the line ends on a node that runs nothing.
    if (!got.run) {
        out.error = {Text::translatable("command.unknown.command"), static_cast<i32>(got.cursor)};
        return;
    }
    out.run = got.run;
}

std::string error_text(const Error& error, std::string_view line) {
    std::string out = error.message.plain();
    if (error.cursor < 0) return out;
    // (Java's characters are UTF-16 units: ten of those, and as many before the place are its number.)
    const usize cursor = std::min(line.size(), static_cast<usize>(error.cursor));
    usize from = cursor;
    for (u32 units = 0; from > 0 && units < 10;) {
        do --from;
        while (from > 0 && (static_cast<u8>(line[from]) & 0xC0) == 0x80);
        units += (static_cast<u8>(line[from]) & 0xF8) == 0xF0 ? 2 : 1;
    }
    out += " at position " + std::to_string(proto::utf16_length(line.substr(0, cursor))) + ": ";
    if (from > 0) out += "...";
    out += line.substr(from, cursor - from);
    return out + "<--[HERE]";
}

// Commands.finishParsing: "...stone extra<--[HERE]" - grey, clickable back into the chat box.
text::Text error_context(std::string_view line, i32 at) {
    const usize cursor = std::min(line.size(), static_cast<usize>(std::max(at, 0)));
    // Ten chars back - Java's, UTF-16 units: a code point outside the BMP counts twice.
    usize from = cursor;
    u32 units = 0;
    while (from > 0 && units < 10) {
        usize prev = from - 1;
        while (prev > 0 && (static_cast<u8>(line[prev]) & 0xC0) == 0x80) --prev;
        const u32 width = from - prev == 4 ? 2 : 1;
        if (units + width > 10) break;
        units += width;
        from = prev;
    }
    std::string command("/");
    command += line;
    Text context = Text().color(text::Color::kGray).suggest_command(command);
    if (from > 0) context.append("...");
    context.append(line.substr(from, cursor - from));
    if (cursor < line.size()) context.append(Text::literal(line.substr(cursor)).color(text::Color::kRed).underlined());
    context.append(Text::translatable("command.context.here").color(text::Color::kRed).italic());
    return context;
}

// ---------------------------------------------------------------------------- the packet

// ClientboundCommandsPacket: the nodes a source of this level can use, numbered breadth first
// from the root (enumerateNodes), each with its children's numbers. (26.4 tells it in the configuration as well: a packet of
// ClientCommonPacketListener.)
void Registry::encode_tree(u8 level, base::ByteBuf& out) const {
    using namespace proto;
    std::vector<u32> order;
    std::vector<u32> number(nodes_.size(), kNone);
    std::deque<u32> queue{0};
    const auto usable = [&](u32 c) { return nodes_[c].level <= level; };
    while (!queue.empty()) {
        const u32 n = queue.front();
        queue.pop_front();
        if (number[n] != kNone) continue;
        number[n] = static_cast<u32>(order.size());
        order.push_back(n);
        for (const u32 c : nodes_[n].children)
            if (usable(c)) queue.push_back(c);
        if (nodes_[n].redirect != kNone) queue.push_back(nodes_[n].redirect);
    }
    const auto put = [&](usize bound, auto&& write) { out.commit(write(out.reserve(bound))); };
    put(10, [&](u8* p) { return put_varint(put_varint(p, ids::play::cb::kCommands), static_cast<u32>(order.size())); });
    for (const u32 id : order) {
        const Node& n = nodes_[id];
        u8 flags = static_cast<u8>(n.kind);  // TYPE_ROOT, TYPE_LITERAL, TYPE_ARGUMENT
        if (n.run) flags |= 4;               // FLAG_EXECUTABLE
        if (n.redirect != kNone) flags |= 8;
        // (26.4: a client is told a fixed list whole, and offers it by itself; what the game has at the moment is asked for.)
        const bool words = !n.offers.empty() && !(n.offers.size() == 1 && n.offers[0].starts_with('@'));
        const u32 completes = n.kind != Node::kArgument ? kNone
                              : words                   ? suggestion::kLiteral
                              : !n.offers.empty()       ? suggestion::kAskServer
                                                        : completed_by(n.type);
        if (completes != kNone) flags |= 16;  // FLAG_CUSTOM_SUGGESTIONS
        if (n.level > kAll) flags |= 32;      // FLAG_RESTRICTED: not for a source without permissions
        u32 children = 0;
        for (const u32 c : n.children) children += usable(c);
        usize offered = 0;
        if (words)
            for (const std::string& word : n.offers) offered += str_bound(word);
        put(1 + 5 + children * 5 + 5 + 5 + n.name.size() + 64 + offered, [&](u8* p) {
            p = put_varint(put_u8(p, flags), children);
            for (const u32 c : n.children)
                if (usable(c)) p = put_varint(p, number[c]);
            if (n.redirect != kNone) p = put_varint(p, number[n.redirect]);
            if (n.kind == Node::kRoot) return p;
            p = put_str(p, n.name);
            if (n.kind == Node::kLiteral) return p;
            // The argument by its type's number, and what that type says of itself (SerializableArgumentTypes.STREAM_CODEC).
            // (MinMaxBounds.Bounds.createStreamCodec: which of the two there are, and those.)
            const u8 bounds = static_cast<u8>((n.bounded_min ? 1 : 0) | (n.bounded_max ? 2 : 0));
            switch (n.type) {
                case Type::kBool: p = put_varint(p, argument::kBool); break;
                case Type::kInt:
                    p = put_u8(put_varint(p, argument::kInteger), bounds);
                    if (n.bounded_min) p = put_be32(p, static_cast<u32>(static_cast<i32>(n.min)));
                    if (n.bounded_max) p = put_be32(p, static_cast<u32>(static_cast<i32>(n.max)));
                    break;
                case Type::kFloat:
                    p = put_u8(put_varint(p, argument::kFloat), bounds);
                    if (n.bounded_min) p = put_f32(p, static_cast<float>(n.min));
                    if (n.bounded_max) p = put_f32(p, static_cast<float>(n.max));
                    break;
                case Type::kDouble:
                    p = put_u8(put_varint(p, argument::kDouble), bounds);
                    if (n.bounded_min) p = put_f64(p, n.min);
                    if (n.bounded_max) p = put_f64(p, n.max);
                    break;
                case Type::kWord: p = put_varint(p, argument::kWord); break;
                case Type::kString: p = put_varint(p, argument::kQuotedString); break;
                case Type::kCriterion:
                case Type::kGreedy: p = put_varint(p, argument::kGreedyString); break;
                // EntityArgument.STREAM_CODEC: bit 0 a single one, bit 1 players only
                case Type::kEntity: p = put_u8(put_varint(p, argument::kEntity), 1); break;
                case Type::kEntities: p = put_u8(put_varint(p, argument::kEntity), 0); break;
                case Type::kPlayer: p = put_u8(put_varint(p, argument::kEntity), 3); break;
                case Type::kPlayers: p = put_u8(put_varint(p, argument::kEntity), 2); break;
                case Type::kProfile: p = put_varint(p, argument::kGameProfile); break;
                case Type::kBlockPos: p = put_varint(p, argument::kBlockPos); break;
                // Vec3Argument.centerCorrect: a whole number is the middle of its block
                case Type::kVec3: p = put_bool(put_varint(p, argument::kVec3), true); break;
                case Type::kVec3Exact: p = put_bool(put_varint(p, argument::kVec3), false); break;
                case Type::kVec2: p = put_bool(put_varint(p, argument::kVec2), true); break;
                case Type::kRotation: p = put_varint(p, argument::kRotation); break;
                case Type::kBlockState: p = put_varint(p, argument::kBlockState); break;
                case Type::kBlockPredicate: p = put_varint(p, argument::kBlockPredicate); break;
                case Type::kItem: p = put_varint(p, argument::kItemStack); break;
                case Type::kItemPredicate: p = put_varint(p, argument::kItemPredicate); break;
                case Type::kIdentifier:
                case Type::kStorage:
                case Type::kStopwatch:
                case Type::kSound: p = put_varint(p, argument::kResourceLocation); break;
                case Type::kNbtCompound: p = put_varint(p, argument::kNbtCompoundTag); break;
                case Type::kNbtTag: p = put_varint(p, argument::kNbtTag); break;
                case Type::kNbtPath: p = put_varint(p, argument::kNbtPath); break;
                case Type::kComponent: p = put_varint(p, argument::kComponent); break;
                case Type::kSummonable: p = put_str(put_varint(p, argument::kResource), "minecraft:entity_type"); break;
                case Type::kDimension: p = put_varint(p, argument::kDimension); break;
                // ValidatableArgument.codecWithValidation: LootContextParamSets.STREAM_CODEC
                case Type::kSlotSource: p = put_varint(put_varint(p, argument::kSlotSource), n.context); break;
                case Type::kLootModifier: p = put_varint(put_varint(p, argument::kLootModifier), n.context); break;
                case Type::kLootTable: p = put_varint(put_varint(p, argument::kLootTable), n.context); break;
                case Type::kLootPredicate: p = put_varint(put_varint(p, argument::kLootPredicate), n.context); break;
                case Type::kIntProvider: p = put_varint(put_varint(p, argument::kContextIntProvider), n.context); break;
                case Type::kFloatProvider: p = put_varint(put_varint(p, argument::kContextFloatProvider), n.context); break;
                case Type::kSlot: p = put_varint(p, argument::kItemSlot); break;
                case Type::kMessage: p = put_varint(p, argument::kMessage); break;
                case Type::kAnchor: p = put_varint(p, argument::kEntityAnchor); break;
                case Type::kGamemode: p = put_varint(p, argument::kGamemode); break;
                case Type::kSwingAnimation: p = put_varint(p, argument::kSwingAnimation); break;
                case Type::kTeam: p = put_varint(p, argument::kTeam); break;
                case Type::kTeamColor: p = put_varint(p, argument::kTeamColor); break;
                case Type::kHexColor: p = put_varint(p, argument::kHexColor); break;
                // TimeArgument.STREAM_CODEC: bounds, as a number has them. TimeArgument.time() is one from nought on; one with no
                // least (Bounds.ANY: `time add`) is written here as from the least int on.
                case Type::kTime: {
                    const i32 least = n.bounded_min ? static_cast<i32>(n.min) : 0;
                    p = put_u8(put_varint(p, argument::kTime), least == INT32_MIN ? 0 : 1);
                    if (least != INT32_MIN) p = put_be32(p, static_cast<u32>(least));
                    break;
                }
                case Type::kClock: p = put_str(put_varint(p, argument::kResource), "minecraft:world_clock"); break;
                case Type::kTimeline: p = put_str(put_varint(p, argument::kResource), "minecraft:timeline"); break;
                case Type::kAttributeModifier:
                case Type::kBossBar:
                case Type::kTimeMarker: p = put_varint(p, argument::kResourceLocation); break;
                case Type::kAttribute: p = put_str(put_varint(p, argument::kResource), "minecraft:attribute"); break;
                case Type::kDamageType: p = put_str(put_varint(p, argument::kResource), "minecraft:damage_type"); break;
                case Type::kEnchantment: p = put_str(put_varint(p, argument::kResource), "minecraft:enchantment"); break;
                case Type::kIntRange: p = put_varint(p, argument::kIntRange); break;
                case Type::kFloatRange: p = put_varint(p, argument::kFloatRange); break;
                case Type::kSwizzle: p = put_varint(p, argument::kSwizzle); break;
                case Type::kHeightmap: p = put_varint(p, argument::kHeightmap); break;
                case Type::kUuid: p = put_varint(p, argument::kUuid); break;
                case Type::kEffectOrTag: p = put_str(put_varint(p, argument::kResourceOrTag), "minecraft:mob_effect"); break;
                case Type::kStructure:
                    p = put_str(put_varint(p, argument::kResourceOrTag), "minecraft:worldgen/structure");
                    break;
                case Type::kAdvancement: p = put_str(put_varint(p, argument::kResource), "minecraft:advancement"); break;
                case Type::kBiomeOrTag: p = put_str(put_varint(p, argument::kResourceOrTag), "minecraft:worldgen/biome"); break;
                case Type::kPoiOrTag:
                    p = put_str(put_varint(p, argument::kResourceOrTag), "minecraft:point_of_interest_type");
                    break;
                // (An objective is asked for without the tree saying so, as a structure is: a client has no list of those
                // that are not shown.)
                case Type::kObjective:
                case Type::kTriggerObjective: p = put_varint(p, argument::kObjective); break;
                case Type::kCriteria: p = put_varint(p, argument::kObjectiveCriteria); break;
                case Type::kOperation: p = put_varint(p, argument::kOperation); break;
                case Type::kDisplaySlot: p = put_varint(p, argument::kScoreboardSlot); break;
                case Type::kStyle: p = put_varint(p, argument::kStyle); break;
                // ScoreHolderArgument.multiple
                case Type::kScoreHolder: p = put_bool(put_varint(p, argument::kScoreHolder), false); break;
                case Type::kScoreHolders: p = put_bool(put_varint(p, argument::kScoreHolder), true); break;
                case Type::kRecipe: p = put_str(put_varint(p, argument::kResource), "minecraft:recipe"); break;
                case Type::kParticle: p = put_varint(p, argument::kParticle); break;
                case Type::kDialog: p = put_varint(p, argument::kDialog); break;
                case Type::kPostEffect: p = put_varint(p, argument::kResourceLocation); break;
                case Type::kColumnPos: p = put_varint(p, argument::kColumnPos); break;
                case Type::kBiome: p = put_str(put_varint(p, argument::kResource), "minecraft:worldgen/biome"); break;
                case Type::kFeature: p = put_varint(p, argument::kFeature); break;
                case Type::kStructureKey: p = put_str(put_varint(p, argument::kResource), "minecraft:worldgen/structure"); break;
                case Type::kTemplatePool:
                    p = put_str(put_varint(p, argument::kResource), "minecraft:worldgen/template_pool");
                    break;
                case Type::kTemplate: p = put_varint(p, argument::kResourceLocation); break;
                case Type::kTemplateRotation: p = put_varint(p, argument::kTemplateRotation); break;
                case Type::kTemplateMirror: p = put_varint(p, argument::kTemplateMirror); break;
                case Type::kFunction: p = put_varint(p, argument::kFunction); break;
                case Type::kTests: p = put_str(put_varint(p, argument::kResourceSelector), "minecraft:test_instance"); break;
            }
            // SerializableSuggestionTypes.STREAM_CODEC: its type's number, and of `literal` the words
            if (completes == kNone) return p;
            p = put_varint(p, completes);
            if (words) {
                p = put_varint(p, static_cast<u32>(n.offers.size()));
                for (const std::string& word : n.offers) p = put_str(p, word);
            }
            return p;
        });
    }
    put(5, [&](u8* p) { return put_varint(p, 0); });  // rootIndex
}

// ---------------------------------------------------------------------------- suggestions

bool suggests_resource(std::string_view typed, std::string_view id) {
    if (typed.find(':') != std::string_view::npos) return matches_sub_str(typed, id);
    const usize colon = id.find(':');
    return matches_sub_str(typed, id.substr(0, colon)) || matches_sub_str(typed, id.substr(colon + 1));
}
bool suggests_word(std::string_view typed, std::string_view word) { return matches_sub_str(typed, lower(word)); }

// CommandDispatcher.getCompletionSuggestions for the end of the line: the node the line's last
// word would be a child of (CommandContextBuilder.findSuggestionContext), what each of its
// children offers for that word, and all of it as one list (Suggestions.merge).
void Registry::suggest(std::string_view line, u8 level, Ask ask, void* ctx, Suggestions& out) const {
    Reading begin, got;
    parse_nodes(0, line, 0, level, std::move(begin), got);
    read_on(line, level, got);
    const std::vector<Parsed::Step>& steps = got.steps;
    const u32 cursor = static_cast<u32>(line.size());
    u32 parent = 0, start = 0;
    usize before = 0;  // how many steps stand before the word
    if (!steps.empty() && steps.back().end < cursor) {
        parent = steps.back().node;
        start = steps.back().end + 1;
        before = steps.size();
    } else {
        for (usize i = 0; i < steps.size(); ++i) {
            if (steps[i].start <= cursor && cursor <= steps[i].end) {
                start = steps[i].start;
                before = i;
                break;
            }
            parent = steps[i].node;
            before = i + 1;
        }
    }
    start = std::min(start, cursor);
    if (nodes_[parent].redirect != kNone) parent = nodes_[parent].redirect;
    const std::vector<Parsed::Step> context(steps.begin(), steps.begin() + static_cast<std::ptrdiff_t>(before));
    const std::string_view remaining = line.substr(start);
    const std::string typed = lower(remaining);

    // One suggestion: what would stand in line[from, cursor).
    struct One {
        u32 from;
        std::string text, tip;
    };
    std::vector<One> found;
    const auto offer = [&](u32 from, std::string_view text, std::string_view tip = {}) {
        // SuggestionsBuilder.suggest: not what is there already
        if (text != line.substr(from)) found.push_back({from, std::string(text), std::string(tip)});
    };
    const auto loot_names = [&](LootRegistry which) {
        each_loot_name(packs_ ? packs_->get() : nullptr, which, [&](std::string_view id) {
            if (suggests_resource(typed, id)) offer(start, id);
        });
    };
    const auto entries_of = [&](u32 registry) {  // SharedSuggestionProvider.suggestRegistryElements: those that can be had
        const proto::reg::Registry& all = proto::reg::registries[registry];
        proto::reg::each(all, [&](u32 number) {
            if (suggests_resource(typed, all.names[number])) offer(start, all.names[number]);
        });
    };
    std::vector<std::string> asked;
    for (const u32 c : nodes_[parent].children) {
        const Node& n = nodes_[c];
        if (n.level > level) continue;
        if (n.kind == Node::kLiteral) {  // LiteralCommandNode.listSuggestions
            if (lower(n.name).starts_with(typed)) offer(start, n.name);
        } else if (n.offers.size() == 1 && n.offers[0].starts_with('@')) {  // ...suggest(Iterable<String>): a list of the game's
            asked.clear();
            const bool ids = n.offers[0].starts_with("@@");  // ...or suggestResource
            if (ask) ask(ctx, {n.type, context, typed, std::string_view(n.offers[0]).substr(ids ? 2 : 1)}, asked);
            for (const std::string& text : asked)
                if (ids ? suggests_resource(typed, text) : matches_sub_str(typed, lower(text))) offer(start, text);
        } else if (!n.offers.empty()) {  // SharedSuggestionProvider.suggest(String[]), in place of the type's own
            for (const std::string& word : n.offers)
                if (matches_sub_str(typed, lower(word))) offer(start, word);
        } else if (n.type == Type::kBool) {  // BoolArgumentType.listSuggestions
            for (const std::string_view word : {"true", "false"})
                if (word.starts_with(typed)) offer(start, word);
        } else if (n.type == Type::kTime) {  // TimeArgument.listSuggestions: the units, behind a number
            Reader r{line, start};
            double value;
            Error ignored;
            if (!read_double(r, value, ignored, true)) continue;
            const std::string unit = lower(line.substr(r.at));
            for (const std::string_view u : {"d", "s", "t", ""})
                if (matches_sub_str(unit, u)) offer(r.at, u);
        } else if (n.type == Type::kTimeline || n.type == Type::kTimeMarker || n.type == Type::kAttributeModifier ||
                   n.type == Type::kStructure || n.type == Type::kBossBar || n.type == Type::kRecipe ||
                   n.type == Type::kAdvancement || n.type == Type::kFunction || n.type == Type::kStorage ||
                   n.type == Type::kStopwatch || n.type == Type::kFeature || n.type == Type::kStructureKey ||
                   n.type == Type::kTemplatePool || n.type == Type::kTemplate || n.type == Type::kTests ||
                   n.type == Type::kCriterion) {  // SharedSuggestionProvider.suggestResource (of a criterion suggest)
            asked.clear();
            if (ask) ask(ctx, {n.type, context, typed}, asked);
            for (const std::string& id : asked) offer(start, id);
        } else if (n.type == Type::kDimension) {  // DimensionArgument.listSuggestions: the levels there are, which the game knows
            asked.clear();
            if (ask) ask(ctx, {n.type, context, typed}, asked);
            for (const std::string& name : asked)
                if (suggests_resource(typed, name)) offer(start, name);
        } else if (n.type == Type::kSlotSource || n.type == Type::kSlot) {
            // SlotSourceArgument.listSuggestions: the names, and the elements of the registry; SlotArgument's: singleSlotNames
            for (const item::SlotRange& range : item::slot_ranges())
                if ((n.type == Type::kSlotSource || range.slots.size() == 1) && matches_sub_str(typed, lower(range.name)))
                    offer(start, range.name);
            if (n.type == Type::kSlotSource) loot_names(LootRegistry::kSlotSource);
        } else if (n.type == Type::kLootTable || n.type == Type::kLootPredicate || n.type == Type::kLootModifier ||
                   n.type == Type::kIntProvider || n.type == Type::kFloatProvider) {  // ResourceOrIdArgument: ELEMENTS
            loot_names(n.type == Type::kLootTable       ? LootRegistry::kTable
                       : n.type == Type::kLootPredicate ? LootRegistry::kPredicate
                       : n.type == Type::kLootModifier  ? LootRegistry::kModifier
                       : n.type == Type::kIntProvider   ? LootRegistry::kInt
                                                        : LootRegistry::kFloat);
        } else if (n.type == Type::kAttribute) {  // ResourceArgument.listSuggestions: the registry's elements
            for (const entity::attr::Info& info : entity::attr::kInfo)
                if (suggests_resource(typed, info.name)) offer(start, info.name);
        } else if (n.type == Type::kDamageType) {
            entries_of(proto::reg::damage_type::kRegistry);
        } else if (n.type == Type::kEffectOrTag) {  // (a client knows them and their tags by itself, and does not ask)
            if (typed.empty() || typed.starts_with('#'))
                each_tag("minecraft:mob_effect", [&](std::string_view tag) {
                    if (suggests_resource(typed.substr(typed.empty() ? 0 : 1), tag)) offer(start, "#" + std::string(tag));
                });
            for (const proto::gen::effect::Info& info : proto::gen::effect::kInfo)
                if (suggests_resource(typed, info.name)) offer(start, info.name);
        } else if (n.type == Type::kEnchantment) {
            entries_of(proto::reg::enchantment::kRegistry);
        } else if (n.type == Type::kObjective || n.type == Type::kTriggerObjective || n.type == Type::kTeam) {
            // ...suggest(Collection<String>): getObjectiveNames, getAllTeams (of the teams a client knows by itself, and does not
            // ask)
            asked.clear();
            if (ask) ask(ctx, {n.type, context, typed}, asked);
            for (const std::string& name : asked)
                if (matches_sub_str(typed, lower(name))) offer(start, name);
        } else if (n.type == Type::kBiome || n.type == Type::kBiomeOrTag) {  // (a client knows them by itself, and does not ask)
            const bool tags = n.type == Type::kBiomeOrTag && (typed.empty() || typed.starts_with('#'));
            if (tags)
                each_tag("minecraft:worldgen/biome", [&](std::string_view tag) {
                    if (suggests_resource(typed.substr(typed.empty() ? 0 : 1), tag)) offer(start, "#" + std::string(tag));
                });
            entries_of(proto::reg::worldgen_biome::kRegistry);
        } else if (n.type == Type::kPoiOrTag) {  // (...nor these)
            if (typed.empty() || typed.starts_with('#'))
                each_tag("minecraft:point_of_interest_type", [&](std::string_view tag) {
                    if (suggests_resource(typed.substr(typed.empty() ? 0 : 1), tag)) offer(start, "#" + std::string(tag));
                });
            for (const std::string_view name : proto::gen::poi::kNames)
                if (suggests_resource(typed, name)) offer(start, name);
        } else if (n.type == Type::kTemplateRotation || n.type == Type::kTemplateMirror) {
            for (const std::string_view name : n.type == Type::kTemplateRotation
                                                   ? std::span<const std::string_view>(kTemplateRotations)
                                                   : std::span<const std::string_view>(kTemplateMirrors))
                if (matches_sub_str(typed, name)) offer(start, name);
        } else if (n.type == Type::kTeamColor) {  // TeamColorArgument.listSuggestions
            for (const std::string_view name : kTeamColors)
                if (matches_sub_str(typed, name)) offer(start, name);
        } else if (n.type == Type::kHexColor) {  // HexColorArgument.listSuggestions: its EXAMPLES
            for (const std::string_view example : {"F00", "FF0000"})
                if (matches_sub_str(typed, lower(example))) offer(start, example);
        } else if (n.type == Type::kScoreHolder || n.type == Type::kScoreHolders) {  // SUGGEST_SCORE_HOLDERS
            asked.clear();
            if (ask) ask(ctx, {n.type, context, typed}, asked);
            suggest_selector(
                line, start, level >= kGamemasters,
                [&](u32 where) {
                    const std::string word = lower(line.substr(where));
                    for (const std::string& name : asked)
                        if (matches_sub_str(word, lower(name))) offer(where, name);
                },
                offer);
        } else if (n.type == Type::kCriteria) {  // ObjectiveCriteriaArgument.listSuggestions
            criterion::each_name([&](const std::string& name) {
                if (matches_sub_str(typed, lower(name))) offer(start, name);
            });
        } else if (n.type == Type::kOperation) {
            for (const std::string_view op : kOperations)
                if (matches_sub_str(typed, op)) offer(start, op);
        } else if (n.type == Type::kDisplaySlot) {
            for (const std::string_view slot : display_slot::kNames)
                if (matches_sub_str(typed, slot)) offer(start, slot);
        } else if (n.type == Type::kHeightmap) {
            for (const std::string_view kind : kHeightmaps)
                if (matches_sub_str(typed, kind)) offer(start, kind);
        } else if (n.type == Type::kParticle) {  // suggestResource: the registry's elements
            for (const std::string_view name : particle_names())
                if (suggests_resource(typed, name)) offer(start, name);
        } else if (n.type == Type::kDialog) {
            const proto::reg::Registry& dialogs = proto::reg::registries[proto::reg::dialog::kRegistry];
            proto::reg::each(dialogs, [&](u32 number) {
                if (const std::string_view name = dialogs.names[number]; suggests_resource(typed, name)) offer(start, name);
            });
        }
    }
    out = {};
    if (found.empty()) return;  // Suggestions.EMPTY
    // Suggestions.create: every text stretched over the range they cover together, each once,
    // in order (compareToIgnoreCase).
    u32 from = cursor;
    for (const One& s : found) from = std::min(from, s.from);
    out.start = from;
    out.length = cursor - from;
    for (One& s : found) s.text.insert(0, line.substr(from, s.from - from));
    std::sort(found.begin(), found.end(), [](const One& a, const One& b) {
        const std::string x = lower(a.text), y = lower(b.text);
        return x != y ? x < y : a.text < b.text;
    });
    found.erase(std::unique(found.begin(), found.end(), [](const One& a, const One& b) { return a.text == b.text; }),
                found.end());
    const bool tips = std::any_of(found.begin(), found.end(), [](const One& s) { return !s.tip.empty(); });
    if (found.size() > 1000) found.resize(1000);  // ServerCommandSuggestionsProvider.MAX_COMMAND_SUGGESTIONS
    for (One& s : found) {
        out.texts.push_back(std::move(s.text));
        if (tips) out.tips.push_back(std::move(s.tip));
    }
}

// ---------------------------------------------------------------------------- usage

std::string Registry::usage_text(u32 node) const {
    const Node& n = nodes_[node];
    return n.kind == Node::kArgument ? "<" + n.name + ">" : n.name;
}

// CommandDispatcher.getSmartUsage(node, source, optional, deep)
std::string Registry::smart_usage(u32 node, u8 level, bool optional, bool deep) const {
    const Node& n = nodes_[node];
    const std::string self = optional ? "[" + usage_text(node) + "]" : usage_text(node);
    const bool child_optional = n.run != nullptr;
    if (deep) return self;
    if (n.redirect != kNone) return self + " " + (n.redirect == 0 ? std::string("...") : "-> " + usage_text(n.redirect));
    std::vector<u32> children;
    for (const u32 c : n.children)
        if (nodes_[c].level <= level) children.push_back(c);
    if (children.size() == 1) return self + " " + smart_usage(children[0], level, child_optional, child_optional);
    if (children.size() > 1) {
        std::vector<std::string> usages;
        for (const u32 c : children) {
            std::string u = smart_usage(c, level, child_optional, true);
            if (std::find(usages.begin(), usages.end(), u) == usages.end()) usages.push_back(std::move(u));
        }
        if (usages.size() == 1) return self + " " + (child_optional ? "[" + usages[0] + "]" : usages[0]);
        std::string all = child_optional ? "[" : "(";
        for (usize i = 0; i < children.size(); ++i) {
            if (i) all += "|";
            all += usage_text(children[i]);
        }
        all += child_optional ? "]" : ")";
        return self + " " + all;
    }
    return self;
}

bool Registry::usage(std::string_view line, u8 level, std::vector<std::string>& out) const {
    u32 node = 0;
    if (!line.empty()) {
        Parsed parsed;
        parse(line, level, parsed);
        if (!parsed.any) return false;
        node = parsed.last_node;
    }
    const bool optional = nodes_[node].run != nullptr;
    for (const u32 c : nodes_[node].children)
        if (nodes_[c].level <= level) out.push_back(smart_usage(c, level, optional, false));
    return true;
}

}  // namespace server::cmd
