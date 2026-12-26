// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/pattern.hpp"

#include <algorithm>

namespace server::packs {

namespace {

constexpr usize kMostSteps = 20'000;  // of a program: "(a{1000}){1000}" is none
constexpr u32 kDeepest = 200;         // groups in one another
// What one text may cost. A pattern that goes over it - "(a|a)*b" has two to the power of the text's length ways to fail -
// matches nothing. (Vanilla tries them all.)
constexpr u32 kMostTries = 2'000'000;
constexpr u32 kDeepestTry = 8'000;

bool word_byte(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

}  // namespace

// ---------------------------------------------------------------------------- reading one

struct Pattern::Compiler {
    std::string_view s;
    Allowance& may;
    Pattern& out;
    std::string& why;
    usize at = 0;
    u32 deep = 0;
    bool any_case = false, dot_all = false;

    std::vector<Step>& steps() { return out.steps_; }
    bool more() const { return at < s.size(); }
    bool eat(std::string_view word) {
        if (!s.substr(at).starts_with(word)) return false;
        at += word.size();
        return true;
    }
    bool no(std::string_view what) {
        why = std::string(what) + " near index " + std::to_string(at);
        return false;
    }

    static void put(Set& set, u8 c) { set[c >> 6] |= 1ull << (c & 63); }
    static bool has(const Set& set, u8 c) { return (set[c >> 6] >> (c & 63) & 1) != 0; }
    static void range(Set& set, u8 from, u8 to) {
        for (u32 c = from; c <= to; ++c) put(set, static_cast<u8>(c));
    }
    static Set inverted(Set set) {
        for (u64& w : set) w = ~w;
        return set;
    }
    static void add(Set& to, const Set& from) {
        for (usize i = 0; i < to.size(); ++i) to[i] |= from[i];
    }
    void fold(Set& set) const {
        if (!any_case) return;
        for (u32 c = 'a'; c <= 'z'; ++c) {
            if (has(set, static_cast<u8>(c))) put(set, static_cast<u8>(c - 32));
            if (has(set, static_cast<u8>(c - 32))) put(set, static_cast<u8>(c));
        }
    }

    bool emit(Step step) {
        if (steps().size() >= kMostSteps) return no("Too large a pattern");
        if (!may.step()) return no(may.why());
        steps().push_back(step);
        return true;
    }
    bool one_of(Set set) {
        fold(set);
        const auto same = std::find(out.sets_.begin(), out.sets_.end(), set);
        const i32 which = static_cast<i32>(same - out.sets_.begin());
        if (same == out.sets_.end()) out.sets_.push_back(set);
        return emit(Step{Step::kSet, which});
    }

    // \d, \w, \s and their opposites: a set of more than one.
    static bool shorthand(char c, Set& set) {
        Set of{};
        switch (c | 32) {
            case 'd': range(of, '0', '9'); break;
            case 'w': range(of, 'a', 'z'), range(of, 'A', 'Z'), range(of, '0', '9'), put(of, '_'); break;
            case 's':
                for (const char w : {' ', '\t', '\n', '\v', '\f', '\r'}) put(of, static_cast<u8>(w));
                break;
            default: return false;
        }
        add(set, c & 32 ? of : inverted(of));
        return true;
    }
    // \p{Lower} and the other ASCII classes.
    bool posix(bool opposite, Set& set) {
        if (!eat("{")) return no("Unknown character property name");
        const usize end = s.find('}', at);
        if (end == std::string_view::npos) return no("Unclosed character family");
        const std::string_view name = s.substr(at, end - at);
        Set of{};
        const auto letters = [&] { range(of, 'a', 'z'), range(of, 'A', 'Z'); };
        if (name == "Lower")
            range(of, 'a', 'z');
        else if (name == "Upper")
            range(of, 'A', 'Z');
        else if (name == "ASCII")
            range(of, 0, 127);
        else if (name == "Alpha")
            letters();
        else if (name == "Digit")
            range(of, '0', '9');
        else if (name == "Alnum")
            letters(), range(of, '0', '9');
        else if (name == "Punct")
            range(of, '!', '/'), range(of, ':', '@'), range(of, '[', '`'), range(of, '{', '~');
        else if (name == "Graph")
            range(of, '!', '~');
        else if (name == "Print")
            range(of, ' ', '~');
        else if (name == "Blank")
            put(of, ' '), put(of, '\t');
        else if (name == "Cntrl")
            range(of, 0, 31), put(of, 127);
        else if (name == "XDigit")
            range(of, '0', '9'), range(of, 'a', 'f'), range(of, 'A', 'F');
        else if (name == "Space")
            shorthand('s', of);
        else
            return no("Unknown character property name {" + std::string(name) + "}");
        at = end + 1;
        add(set, opposite ? inverted(of) : of);
        return true;
    }
    bool hex(u32 digits, u32& value) {
        value = 0;
        for (u32 i = 0; i < digits; ++i, ++at) {
            const char c = more() ? s[at] : '\0';
            const u32 v = c >= '0' && c <= '9'                 ? static_cast<u32>(c - '0')
                          : (c | 32) >= 'a' && (c | 32) <= 'f' ? static_cast<u32>((c | 32) - 'a' + 10)
                                                               : 16;
            if (v > 15) return no("Illegal hexadecimal escape sequence");
            value = value * 16 + v;
        }
        return true;
    }
    // What stands behind a backslash and is one character.
    bool escaped(char c, u8& value) {
        u32 v = 0;
        switch (c) {
            case 't': value = '\t'; return true;
            case 'n': value = '\n'; return true;
            case 'r': value = '\r'; return true;
            case 'f': value = '\f'; return true;
            case 'a': value = 7; return true;
            case 'e': value = 27; return true;
            case 'x':
                if (!hex(2, v)) return false;
                break;
            case 'u':
                if (!hex(4, v)) return false;
                if (v > 127) return no("A character that no name of a pack has");
                break;
            default:
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                    return no("Illegal/unsupported escape sequence");
                value = static_cast<u8>(c);
                return true;
        }
        value = static_cast<u8>(v);
        return true;
    }

    // Behind the '[' (`outer`: up to its ']'), or behind "&&".
    bool set_of(Set& set, bool outer) {
        if (++deep > kDeepest) return no("Too many classes in one another");
        const bool opposite = outer && eat("^");
        Set of{};
        bool first = true;
        for (;; first = false) {
            if (!more()) return no("Unclosed character class");
            if (s[at] == ']' && !(first && outer)) break;
            if (eat("&&")) {
                Set with{};
                if (more() && s[at] == ']') continue;  // ("[a&&]" is "[a]")
                if (!set_of(with, false)) return false;
                for (usize i = 0; i < of.size(); ++i) of[i] &= with[i];
                break;  // (what follows was the right side's)
            }
            if (eat("[")) {
                if (!set_of(of, true)) return false;
                continue;
            }
            u8 from = static_cast<u8>(s[at++]);
            if (from == '\\') {
                if (!more()) return no("Illegal/unsupported escape sequence");
                const char c = s[at++];
                if (shorthand(c, of)) continue;
                if (c == 'p' || c == 'P') {
                    if (!posix(c == 'P', of)) return false;
                    continue;
                }
                if (!escaped(c, from)) return false;
            }
            u8 to = from;
            if (at + 1 < s.size() && s[at] == '-' && s[at + 1] != ']' && s[at + 1] != '[') {
                ++at;
                to = static_cast<u8>(s[at++]);
                if (to == '\\') {
                    if (!more()) return no("Illegal/unsupported escape sequence");
                    const char c = s[at++];
                    if (!escaped(c, to)) return false;
                }
                if (to < from) return no("Illegal character range");
            }
            range(of, from, to);
        }
        if (outer) ++at;  // the ']'
        fold(of);
        add(set, opposite ? inverted(of) : of);
        --deep;
        return true;
    }

    bool group() {
        if (++deep > kDeepest) return no("Too many groups in one another");
        const bool was_any_case = any_case, was_dot_all = dot_all;
        Step::Op op = Step::kJump;  // (none)
        bool opposite = false;
        if (eat("?")) {
            if (eat(":")) {
            } else if (eat(">")) {
                op = Step::kAtomic;
            } else if (eat("=")) {
                op = Step::kAhead;
            } else if (eat("!")) {
                op = Step::kAhead, opposite = true;
            } else if (eat("<=")) {
                op = Step::kBehind;
            } else if (eat("<!")) {
                op = Step::kBehind, opposite = true;
            } else if (eat("<")) {  // a group with a name, which nothing here asks for
                const usize end = s.find('>', at);
                if (end == std::string_view::npos || end == at) return no("named capturing group is missing trailing '>'");
                at = end + 1;
            } else {
                bool on = true;
                for (; more() && s[at] != ')' && s[at] != ':'; ++at) {
                    if (s[at] == '-')
                        on = false;
                    else if (s[at] == 'i')
                        any_case = on;
                    else if (s[at] == 's')
                        dot_all = on;
                    else
                        return no("Unknown inline modifier");
                }
                if (!more()) return no("Unknown group type");
                if (s[at++] == ')') {  // (from here on, to the end of the group it stands in)
                    --deep;
                    return true;
                }
            }
        }
        const usize head = steps().size();
        if (op != Step::kJump && !emit({op, 0, opposite})) return false;
        if (!alternatives()) return false;
        if (!eat(")")) return no("Unclosed group");
        if (op != Step::kJump) {
            if (!emit({Step::kDone})) return false;
            steps()[head].a = static_cast<i32>(steps().size() - head);
        }
        any_case = was_any_case, dot_all = was_dot_all;
        --deep;
        return true;
    }

    // One of what a quantifier may stand behind. `nothing`: it was a word that stands for nothing (flags).
    bool atom() {
        const char c = s[at++];
        switch (c) {
            case '(': return group();
            case '[': {
                Set set{};
                return set_of(set, true) && one_of(set);
            }
            case '.': {
                Set lines{};
                if (!dot_all) put(lines, '\n'), put(lines, '\r');
                return one_of(inverted(lines));
            }
            case '^': return emit({Step::kBegin});
            case '$': return emit({Step::kEnd});
            case '*':
            case '+':
            case '?': --at; return no(std::string("Dangling meta character '") + c + "'");
            case '{': --at; return no("Illegal repetition");
            case '\\': break;
            default: {
                Set one{};
                put(one, static_cast<u8>(c));
                return one_of(one);
            }
        }
        if (!more()) return no("Illegal/unsupported escape sequence");
        const char e = s[at++];
        Set set{};
        switch (e) {
            case 'A': return emit({Step::kBegin});
            case 'Z': return emit({Step::kEnd});
            case 'z': return emit({Step::kVery});
            case 'b': return emit({Step::kWord});
            case 'B': return emit({Step::kWord, 1});
            case 'p':
            case 'P': return posix(e == 'P', set) && one_of(set);
            case 'Q': {
                const usize end = std::min(s.find("\\E", at), s.size());
                for (; at < end; ++at) {
                    Set one{};
                    put(one, static_cast<u8>(s[at]));
                    if (!one_of(one)) return false;
                }
                at = std::min(at + 2, s.size());
                return true;
            }
            default: break;
        }
        if (shorthand(e, set)) return one_of(set);
        u8 one = 0;
        if (!escaped(e, one)) return false;
        put(set, one);
        return one_of(set);
    }

    // The steps from `from` on, once more behind all there are. (Every way in them is counted from the step it stands in.)
    bool again(usize from, usize count) {
        for (usize i = 0; i < count; ++i)
            if (const Step copy = steps()[from + i]; !emit(copy)) return false;
        return true;
    }
    bool number(u32& n) {
        const usize from = at;
        n = 0;
        for (; more() && s[at] >= '0' && s[at] <= '9'; ++at) n = std::min<u32>(n * 10 + static_cast<u32>(s[at] - '0'), 1'000'000);
        return at != from;
    }

    bool quantified() {
        const usize from = steps().size();
        const bool quoted = s.substr(at).starts_with("\\Q");
        if (!atom()) return false;
        usize first = from;
        if (quoted && steps().size() > from) first = steps().size() - 1;  // (a quantifier behind \E is of the last letter)
        u32 least = 0, most = ~0u;
        if (eat("*")) {
        } else if (eat("+")) {
            least = 1;
        } else if (eat("?")) {
            most = 1;
        } else if (more() && s[at] == '{') {
            ++at;
            if (!number(least)) return no("Illegal repetition");
            most = least;
            if (eat(",") && !number(most)) most = ~0u;
            if (!eat("}")) return no("Unclosed counted closure");
            if (most < least) return no("Illegal repetition range");
        } else {
            return true;
        }
        const bool lazy = eat("?"), possessive = !lazy && eat("+");
        const std::vector<Step> body(steps().begin() + static_cast<std::ptrdiff_t>(first), steps().end());
        const i32 n = static_cast<i32>(body.size());
        if (n == 0) return true;  // (a flag, \Q\E: as often as one likes it is nothing)
        if (!may.step(body.size())) return no(may.why());
        steps().resize(first);
        const usize head = steps().size();
        if (possessive && !emit({Step::kAtomic})) return false;
        const auto put_body = [&] {
            for (const Step& step : body)
                if (!emit(step)) return false;
            return true;
        };
        const auto split = [&](i32 past) { return emit(lazy ? Step{Step::kSplit, past, 1} : Step{Step::kSplit, 1, past}); };
        for (u32 i = 0; i < least; ++i)
            if (!put_body()) return false;
        if (most == ~0u) {
            const i32 mark = static_cast<i32>(out.marks_++);
            if (!split(n + 4) || !emit({Step::kMark, mark}) || !put_body() || !emit({Step::kMoved, mark}) ||
                !emit({Step::kJump, -(n + 3)}))
                return false;
        } else {
            for (u32 i = least; i < most; ++i) {
                const i64 rest = static_cast<i64>(most - i) * (n + 1);  // (none of those that are left)
                if (rest > static_cast<i64>(kMostSteps)) return no("Too large a pattern");
                if (!split(static_cast<i32>(rest)) || !put_body()) return false;
            }
        }
        if (possessive) {
            if (!emit({Step::kDone})) return false;
            steps()[head].a = static_cast<i32>(steps().size() - head);
        }
        return true;
    }

    bool sequence() {
        while (more() && s[at] != '|' && s[at] != ')')
            if (!quantified()) return false;
        return true;
    }
    bool alternatives() {
        // a|b|c: split over a; a; on behind them all; split over b; ...
        std::vector<usize> ways_out;
        for (;;) {
            const usize from = steps().size();
            if (!emit({Step::kSplit, 1, 0}) || !sequence()) return false;
            if (!eat("|")) {
                steps()[from] = {Step::kJump, 1};  // (the last of them: there is no other)
                break;
            }
            ways_out.push_back(steps().size());
            if (!emit({Step::kJump})) return false;
            steps()[from].b = static_cast<i32>(steps().size() - from);
        }
        for (const usize w : ways_out) steps()[w].a = static_cast<i32>(steps().size() - w);
        return true;
    }
};

bool Pattern::compile(std::string_view source, Allowance& may, Pattern& out, std::string& why) {
    out = {};
    Compiler c{source, may, out, why};
    if (!c.alternatives()) return false;
    if (c.more()) return c.no("Unmatched closing ')'");
    if (!c.emit({Step::kDone})) return false;
    out.steps_.shrink_to_fit(), out.sets_.shrink_to_fit();
    return may.keep(out.steps_.size() * sizeof(Step) + out.sets_.size() * sizeof(Set)) || c.no(may.why());
}

// ---------------------------------------------------------------------------- carrying one out

struct Pattern::Run {
    const Pattern& p;
    std::string_view text;
    std::vector<usize> marks;
    u32 tries = 0;

    // From step `pc` at `at` to a kDone, where `end` is what it came to - and, where `only` is a place, that one alone.
    bool go(u32 pc, usize at, usize& end, usize only, u32 deep) {
        if (deep > kDeepestTry) return tries = kMostTries, false;
        for (;;) {
            if (++tries > kMostTries) return false;
            const Step& step = p.steps_[pc];
            const auto to = [&](i32 way) { return static_cast<u32>(static_cast<i32>(pc) + way); };
            switch (step.op) {
                case Step::kSet:
                    if (at >= text.size() || !Compiler::has(p.sets_[static_cast<u32>(step.a)], static_cast<u8>(text[at])))
                        return false;
                    ++at, ++pc;
                    break;
                case Step::kSplit:
                    if (go(to(step.a), at, end, only, deep + 1)) return true;
                    pc = to(step.b);
                    break;
                case Step::kJump: pc = to(step.a); break;
                case Step::kBegin:
                    if (at != 0) return false;
                    ++pc;
                    break;
                case Step::kEnd:
                    if (at != text.size() && !(at + 1 == text.size() && text[at] == '\n')) return false;
                    ++pc;
                    break;
                case Step::kVery:
                    if (at != text.size()) return false;
                    ++pc;
                    break;
                case Step::kWord: {
                    const bool before = at > 0 && word_byte(text[at - 1]), behind = at < text.size() && word_byte(text[at]);
                    if ((before != behind) == (step.a != 0)) return false;
                    ++pc;
                    break;
                }
                case Step::kMark: {
                    usize& mark = marks[static_cast<u32>(step.a)];
                    const usize was = mark;
                    mark = at;
                    if (go(pc + 1, at, end, only, deep + 1)) return true;
                    marks[static_cast<u32>(step.a)] = was;
                    return false;
                }
                case Step::kMoved:
                    if (marks[static_cast<u32>(step.a)] == at) return false;
                    ++pc;
                    break;
                case Step::kAtomic: {
                    usize came = 0;
                    if (!go(pc + 1, at, came, kAnywhere, deep + 1)) return false;
                    at = came;
                    pc = to(step.a);
                    break;
                }
                case Step::kAhead: {
                    usize came = 0;
                    if (go(pc + 1, at, came, kAnywhere, deep + 1) == (step.b != 0)) return false;
                    pc = to(step.a);
                    break;
                }
                case Step::kBehind: {
                    bool stands = false;
                    usize came = 0;
                    for (usize from = at + 1; !stands && from-- > 0;) stands = go(pc + 1, from, came, at, deep + 1);
                    if (stands == (step.b != 0)) return false;
                    pc = to(step.a);
                    break;
                }
                case Step::kDone:
                    if (only != kAnywhere && at != only) return false;
                    end = at;
                    return true;
            }
        }
    }
    static constexpr usize kAnywhere = ~usize{0};
};

bool Pattern::find(std::string_view text, Allowance& may) const {
    if (steps_.empty() || !may.step(1 + marks_)) return false;
    Run run{*this, text, std::vector<usize>(marks_, ~usize{0})};
    usize end = 0;
    bool found = false;
    for (usize from = 0; !found && from <= text.size() && run.tries < kMostTries; ++from)
        found = run.go(0, from, end, Run::kAnywhere, 0);
    return may.step(run.tries) && found;
}

bool Pattern::matches(std::string_view text, Allowance& may) const {
    if (steps_.empty() || !may.step(1 + marks_)) return false;
    Run run{*this, text, std::vector<usize>(marks_, ~usize{0})};
    usize end = 0;
    const bool whole = run.go(0, 0, end, text.size(), 0);
    return may.step(run.tries) && whole;
}

}  // namespace server::packs
