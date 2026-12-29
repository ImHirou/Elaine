// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/kept_lines.hpp"

#include <algorithm>
#include <utility>

#include "base/log.hpp"

namespace server {

using text::Text;

// ---------------------------------------------------------------------------- the line's selectors

// Whom a command is about and whom it only reads is its argument's name: a teleport's destination, what somebody is turned to,
// who dealt a `/damage`, whom a spectator watches, who the players of a bar are, whose stacks `/item` takes a copy of, whose tags
// are listed, whom `/spreadplayers` finds places for (it sends them there itself), whom a `/particle` is shown to that is near
// enough.
void selectors_of(std::span<const cmd::Invocation::Step> steps, std::vector<LineSelector>& out) {
    out.clear();
    if (steps.empty()) return;
    const std::string_view root = steps[0].name;
    const bool lists_tags = root == "tag" && steps.back().name == "list";
    for (usize i = 0; i < steps.size(); ++i) {
        if (!steps[i].value) continue;
        const cmd::Value& v = *steps[i].value;
        switch (v.type) {
            case cmd::Type::kEntity:
            case cmd::Type::kEntities:
            case cmd::Type::kPlayer:
            case cmd::Type::kPlayers: {
                const std::string_view name = steps[i].name;
                const bool read = name == "destination" || name == "facingEntity" || name == "cause" || name == "entity" ||
                                  name == "vehicle" || name == "computeTarget" || (root == "spectate" && name == "target") ||
                                  root == "bossbar" || ((root == "item" || root == "data") && name == "source") ||
                                  root == "spreadplayers" || lists_tags || (root == "loot" && name == "target") ||
                                  root == "particle";
                out.push_back({&v.selector, v.type == cmd::Type::kPlayer || v.type == cmd::Type::kPlayers,
                               v.type == cmd::Type::kEntity || v.type == cmd::Type::kPlayer, !read, root == "bossbar"});
                out.back().tags = lists_tags;
                out.back().tag = root == "data" && name == "source";
                if (root == "item" && name == "source")  // (its slots stand behind it)
                    for (usize k = i + 1; k < steps.size() && !out.back().from; ++k)
                        if (steps[k].value) out.back().from = steps[k].value->slots.get();
                break;
            }
            // GameProfileArgument.SelectorResult: who they are is all that is read of them, wherever each is. (One that is a name
            // is no selector: whose it is, Game::Gate says.)
            case cmd::Type::kProfile:
                if (v.selector.uses_selector) out.push_back({&v.selector, true, false, false, true});
                break;
            // Whom a message names: what they are called is all that is read of them.
            case cmd::Type::kMessage:
                for (const cmd::MessagePart& part : v.parts) out.push_back({&part.selector, false, false, false, true});
                break;
            // Whose scores: read, as a bar's players are. (A name is looked up where the line is run: Game::Scores::holders.)
            case cmd::Type::kScoreHolder:
            case cmd::Type::kScoreHolders:
                if (v.selector.uses_selector || v.selector.by_uuid) out.push_back({&v.selector, false, false, false, true});
                break;
            // ...and those a text shows (Game::Scores::resolve) - or whose data it does: that comes with who they are.
            case cmd::Type::kComponent:
                for (const cmd::MessagePart& part : v.parts) {
                    out.push_back({&part.selector, false, false, false, !part.tag});
                    out.back().tag = part.tag;
                }
                break;
            default: break;
        }
    }
}

// ---------------------------------------------------------------------------- what is kept

void KeptLine::clear() {
    name = {};
    own.clear();
    parts.clear();
    run = nullptr, user = nullptr;
    last = {};
    begins = 0;
    in_turn = brings_stacks = of_server = false;
    quick = Quick::kNo;
    steps.clear();
    selectors.clear();
    values.clear();
}

void KeptBody::clear() {
    home = nullptr;
    lines.clear();
    library.reset();
    called.clear();
}
const run::Ref<KeptLine>& KeptBody::line(u32 i) const { return lines[i] ? lines[i] : home->line_of(*this, i); }

void KeptLines::look() {
    if (LIKELY(version_ == registry_.version() && library_ == packs_)) return;
    version_ = registry_.version();
    library_ = packs_;
    ++edition_;
    functions_.clear();
    functions_.resize(library_->functions->all.size());
    for (Known& k : known_) k = {};
    values_.clear();
}

// A value, for whoever says the same: of the functions, whose lines are many and have few words.
std::shared_ptr<const cmd::Value> KeptLines::value_of(cmd::Value&& v, std::string_view words, u8 level, bool share) {
    if (!share) return std::make_shared<const cmd::Value>(std::move(v));
    key_.assign({static_cast<char>(v.type), static_cast<char>(level >= cmd::kGamemasters)});  // (who may write selectors)
    key_ += words;
    std::weak_ptr<const cmd::Value>& at = values_[key_];
    std::shared_ptr<const cmd::Value> known = at.lock();
    if (!known) at = known = std::make_shared<const cmd::Value>(std::move(v));
    return known;
}

KeptLines::Line KeptLines::keep(std::string_view words, u8 level, bool share, cmd::Error& why) {
    cmd::Parsed parsed;
    registry_.parse(words, level, parsed);
    if (!parsed.run) {
        why = std::move(parsed.error);
        return {};
    }
    Line made = lines_.make();
    KeptLine& l = *made;
    if (!share) l.own = words, words = l.own;
    l.name.words = words;
    l.name.level = level;
    l.run = parsed.run;
    l.user = parsed.user;
    std::vector<const cmd::Value*> at(parsed.steps.size(), nullptr);
    for (usize i = 0; i < parsed.steps.size(); ++i) {
        cmd::Parsed::Step& s = parsed.steps[i];
        if (!s.has_value) continue;
        const std::string_view said = words.substr(s.start, s.end - s.start);
        std::shared_ptr<const cmd::Value> v = value_of(std::move(s.value), said, level, share);
        // (Two arguments of one line are two, whatever they say: "@r" twice is two draws - Invocation::named_for.)
        if (std::find(l.values.begin(), l.values.end(), v) != l.values.end()) v = std::make_shared<const cmd::Value>(*v);
        at[i] = l.values.emplace_back(std::move(v)).get();
    }
    // Each context of the line: from behind the node that the one before it goes on at (CommandContext.getChild).
    const auto part = [&](usize from, usize to) {
        KeptLine::Part p;
        static_cast<cmd::Onward&>(p) = registry_.onward(parsed.steps[to - 1].node);
        for (usize i = from, n = 0; i < to && n < std::size(p.v); ++i)
            if (at[i]) p.v[n++] = at[i];
        if (UNLIKELY(p.stage == cmd::Stage::kIfBiome)) {
            const cmd::Value& of = *p.v[1];
            std::vector<u16> biomes;
            if (of.flag)
                cmd::tag_members("minecraft:worldgen/biome", of.text, biomes);
            else
                biomes.push_back(static_cast<u16>(std::min(world::find_biome(of.text), 0xFFFFu)));
            for (const u16 b : biomes)
                if (b != 0xFFFF) {
                    if (p.set.size() <= b >> 6) p.set.resize((b >> 6) + 1);
                    p.set[b >> 6] |= u64{1} << (b & 63);
                }
        }
        return p;
    };
    usize first = 0;
    for (usize i = 0; i + 1 < parsed.steps.size(); ++i) {
        if (!registry_.goes_on(parsed.steps[i].node)) continue;
        // (`run` does nothing to who runs the line: "if (modifier == null) continue".)
        if (registry_.onward(parsed.steps[i].node).stage != cmd::Stage::kNothing) l.parts.push_back(part(first, i + 1));
        first = i + 1;
    }
    l.last = part(first, parsed.steps.size());
    l.begins = parsed.steps[first].start;
    for (usize i = first; i < parsed.steps.size(); ++i) l.steps.push_back({registry_.node_name(parsed.steps[i].node), at[i]});
    selectors_of(l.steps, l.selectors);
    static constexpr std::string_view kDoor[] = {"ban", "ban-ip", "banlist", "pardon", "pardon-ip", "whitelist", "op", "deop"};
    const std::string_view root = l.steps[0].name;
    l.in_turn = std::find(std::begin(kDoor), std::end(kDoor), root) != std::end(kDoor);
    // (What a table gives is drawn once; what is computed is computed once, and where the line is run: of its level, by who runs
    // it.)
    l.brings_stacks = root == "loot" || ((root == "item" || root == "data") &&
                                         std::any_of(l.steps.begin(), l.steps.end(), [](const cmd::Invocation::Step& s) {
                                             return s.value && (s.name == "source" || s.name == "provider");
                                         }));
    if (root == "scoreboard" && l.steps.size() >= 4 && l.steps[1].name == "players" && l.steps[3].value) {
        static constexpr std::pair<std::string_view, KeptLine::Quick> kQuick[] = {
            {"set", KeptLine::Quick::kSet}, {"add", KeptLine::Quick::kAdd},     {"remove", KeptLine::Quick::kRemove},
            {"get", KeptLine::Quick::kGet}, {"reset", KeptLine::Quick::kReset}, {"operation", KeptLine::Quick::kOperation}};
        for (const auto& [what, quick] : kQuick)
            if (l.steps[2].name == what) l.quick = quick;
    }
    l.of_server = l.quick != KeptLine::Quick::kNo || root == "stopwatch" || root == "debug" || root == "perf";
    return made;
}

// (What is not kept is read each time, as vanilla reads every line: a line of a thousand stages is nobody's who has a thousand of
// them.)
bool KeptLines::may_be_kept(const Line& line) {
    return line->values.size() * sizeof(cmd::Value) + line->parts.size() * sizeof(KeptLine::Part) <= kHeaviest;
}

namespace {
// What a ReadLine holds: the line, or what is wrong with those words.
struct Beside {
    KeptLines::Line line;
    u32 edition = 0;
    u8 level = 0;
    std::string words;  // of what is no line
    cmd::Error why{};
};
}  // namespace
void ReadLine::forget() {
    delete static_cast<Beside*>(line_);
    line_ = nullptr;
}

KeptLines::Line KeptLines::read(std::string_view words, u8 level, cmd::Error& why, ReadLine* beside) {
    look();
    if (beside) {
        if (Beside* const its = static_cast<Beside*>(beside->line_); its && its->edition == edition_ && its->level == level) {
            if (LIKELY(its->line)) {
                if (LIKELY(its->line->name.words == words)) return its->line;
            } else if (its->words == words) {
                why = its->why;
                return {};
            }
        }
        *beside = {};
        Line line = read(words, level, why);
        if (!line || may_be_kept(line)) {
            auto* const its = new Beside{line, edition_, level, {}, {}};
            if (!line) its->words = words, its->why = why;
            beside->line_ = its;
        }
        return line;
    }
    // ValidationWrapper.validateStandAlone: who typed it is told that it is wrong, and the log what.
    const auto kept = [&] {
        Line made = keep(words, level, false, why);
        if (UNLIKELY(!made && why.kind == cmd::Error::kNotValid)) LOG_WARN("Failed to validate a line: %s", why.detail.c_str());
        return made;
    };
    if (words.size() > kLongest) return kept();
    const usize hash = std::hash<std::string_view>{}(words) + level;
    Known* const set = &known_[hash % kSets * kWays];
    Known* place = set;
    for (Known* k = set; k < set + kWays; ++k) {
        if (k->line && k->line->name.level == level && k->line->name.words == words) {
            k->used = ++uses_;
            return k->line;
        }
        if (k->used < place->used) place = k;  // (the one that was used longest ago makes room)
    }
    Line made = kept();
    if (made && may_be_kept(made)) *place = {made, ++uses_};
    return made;
}

KeptLines::Line KeptLines::find(const LineName& name) {
    look();
    // (Of a macro those lines have such a name that are none themselves.)
    if (name.library && name.library == library_.get()) return known(name.function).plain->line(name.number);
    cmd::Error why;
    return read(name.words, name.level, why);
}

// ---------------------------------------------------------------------------- functions

const KeptLines::Line& KeptLines::line_of(const KeptBody& body, u32 i) {
    const packs::Function& f = body.library->functions->all[body.function];
    cmd::Error why;
    Line made = keep(f.lines[i], body.library->functions->level, true, why);
    if (UNLIKELY(!made)) {  // (whoever read the packs has read it, by the same tree: this does not happen)
        LOG_ERROR("%s, line %u: %s", f.id.c_str(), f.numbers.size() > i ? f.numbers[i] : i + 1,
                  cmd::error_text(why, f.lines[i]).c_str());
        made = lines_.make();
        made->name.words = f.lines[i];
        made->run = [](cmd::Invocation& in) -> i32 {
            in.failed = true;
            return 0;
        };
    }
    made->name.library = body.library.get();
    made->name.function = body.function;
    made->name.number = i;
    return body.lines[i] = std::move(made);
}

KeptLines::Body KeptLines::lines_of(u32 index, std::string called) {
    Body b = bodies_.make();
    b->home = this, b->library = library_, b->function = index;
    b->called = std::move(called);
    b->lines.resize(library_->functions->all[index].lines.size());
    return b;
}
KeptLines::Function& KeptLines::known(u32 index) {
    std::unique_ptr<Function>& at = functions_[index];
    if (LIKELY(at != nullptr)) return *at;
    const packs::Function& f = library_->functions->all[index];
    at = std::make_unique<Function>();
    at->plain = lines_of(index, f.id);
    for (const std::string& line : f.lines)
        if (line.starts_with('$')) macros::read(std::string_view(line).substr(1), at->parameters, at->templates.emplace_back());
    return *at;
}

KeptLines::Body KeptLines::function(u32 index, nbt::Tag arguments, Text& why) {
    look();
    Function* const at = &known(index);
    if (LIKELY(at->templates.empty())) return at->plain;
    const packs::Function& f = library_->functions->all[index];

    // MacroFunction.instantiate
    if (!arguments) {
        why = Text::translatable("commands.function.error.missing_arguments").arg(f.id);
        return {};
    }
    std::vector<std::string> values;
    for (const std::string& name : at->parameters) {
        const nbt::Tag given = arguments.get(name);
        if (!given) {
            why = Text::translatable("commands.function.error.missing_argument").arg(f.id).arg(name);
            return {};
        }
        values.push_back(macros::text_of(given));
    }
    std::vector<Function::Filled>& filled = at->filled;
    for (usize i = 0; i < filled.size(); ++i) {
        if (filled[i].values != values) continue;
        std::rotate(filled.begin() + static_cast<std::ptrdiff_t>(i), filled.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                    filled.end());
        return filled.back().body;
    }
    if (filled.size() >= kFilled) filled.erase(filled.begin());
    // substituteAndParse: every line of it is read now, and one that cannot be read is all of them.
    Body made = lines_of(index, f.id + "/" + std::to_string(macros::hash_of(at->parameters)));
    std::string words, invalid;
    // "catch (Exception e)", around all of it: what is no command is another error, which goes by.
    const auto cannot = [&](std::string message) {
        why = Text::translatable("commands.function.error.validation").arg(f.id).arg(std::move(message));
        return Body();
    };
    for (usize i = 0, macro = 0; i < f.lines.size(); ++i) {
        if (!f.lines[i].starts_with('$')) {
            made->lines[i] = at->plain->line(static_cast<u32>(i));
            continue;
        }
        cmd::Error wrong;
        if (const u32 units = macros::fill(at->templates[macro++], values, words); UNLIKELY(units != 0)) {
            return cannot(macros::too_long(units, words));  // CommandFunction.checkCommandLineLength: IllegalStateException
        }
        made->lines[i] = keep(words, library_->functions->level, false, wrong);
        if (made->lines[i]) continue;
        if (wrong.kind == cmd::Error::kNotValid) {  // (asked when all of them are read: CommandParser.close)
            if (invalid.empty()) invalid = std::move(wrong.detail);
            continue;
        }
        why = Text::translatable("commands.function.error.parse").arg(f.id).arg(words).arg(cmd::error_text(wrong, words));
        return {};
    }
    if (UNLIKELY(!invalid.empty())) return cannot("Failed to validate function '" + f.id + "': " + invalid);
    filled.push_back({std::move(values), made});
    return made;
}

}  // namespace server
