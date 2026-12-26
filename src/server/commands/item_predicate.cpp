// SPDX-License-Identifier: GPL-3.0-or-later
// `stone[damage=3,count~{min:2},!enchantments|custom_data~{a:1}]`: ItemPredicateArgument and its grammar,
// ComponentPredicateParser (26.3):
//
//     type [ '[' conditions? ']' ]       type:          an item, '#' and a tag, or '*'
//     conditions:    alternatives [ ',' conditions ]        all of them
//     alternatives:  term [ '|' alternatives ]              any of them
//     term:          test, or '!' test
//     test:          component '=' value | predicate '~' value | component
//
// Each rule passes over the whitespace in front of it. What is said of a line that is none of this is what a packrat parser says:
// of all that was tried, the first complaint about the place furthest along (ErrorCollector.LongestOnly).
#include <algorithm>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "nbt/nbt.hpp"
#include "proto/identifier.hpp"
#include "server/commands/command.hpp"
#include "server/items/predicates.hpp"

namespace server::cmd {

using text::Text;

struct ItemTest {
    struct Term {
        enum Kind : u8 {
            kExact,   // component=value: "Objects.equals(expected, itemStack.get(type))"
            kTest,    // predicate~value; a component by itself: itemStack.has(type)
            kCount,   // count=.., count~..: how many there are of it
            kAlways,  // count
        } kind = kAlways;
        bool inverted = false;
        ComponentsFilter exact;
        ComponentTest test;
        Bounds count;

        bool holds(const item::ItemStack& s) const {
            switch (kind) {
                case kExact: return exact.test(StackComponents(s));
                case kTest: return test.matches(StackComponents(s));
                case kCount: return count.matches(static_cast<double>(s.count()));
                default: return true;
            }
        }
    };
    std::vector<std::vector<Term>> all;  // all of them, of each any
};

bool ItemArg::test(const item::ItemStack& s) const {
    if (!any && (is_tag ? std::find(tag_items.begin(), tag_items.end(), s.item()) == tag_items.end() : s.item() != item))
        return false;
    if (LIKELY(!tests)) return true;
    return std::all_of(tests->all.begin(), tests->all.end(), [&](const std::vector<ItemTest::Term>& any_of) {
        return std::any_of(any_of.begin(), any_of.end(), [&](const ItemTest::Term& t) { return t.holds(s) != t.inverted; });
    });
}

namespace {

constexpr std::string_view kCountId = "minecraft:count";  // PSEUDO_COMPONENTS, PSEUDO_PREDICATES

Text tr(std::string_view key) { return Text::translatable(key); }

struct Parser {
    std::string_view s;
    u32 at;
    i64 furthest = -1;
    Error best{};

    bool fail(u32 mark, Text what, u32 cursor) {
        if (static_cast<i64>(mark) > furthest) furthest = mark, best = {std::move(what), static_cast<i32>(cursor)};
        return false;
    }
    bool fail(u32 mark, Text what) { return fail(mark, std::move(what), mark); }
    void skip() {
        while (at < s.size() && (s[at] == ' ' || (s[at] >= '\t' && s[at] <= '\r'))) ++at;
    }
    bool character(char c) {  // StringReaderTerms.character
        skip();
        if (at < s.size() && s[at] == c) return ++at, true;
        return fail(at, tr("argument.literal.incorrect").arg(std::string_view(&c, 1)));
    }
    // ResourceLookupRule: a name, and what `known(id)` finds of it - or says it is, of one that there is not, with the reader
    // behind the name.
    template <class Known>
    bool name(Known&& known) {
        skip();
        const u32 mark = at;
        while (at < s.size() && ((s[at] >= '0' && s[at] <= '9') || (s[at] >= 'a' && s[at] <= 'z') || s[at] == '_' ||
                                 s[at] == ':' || s[at] == '/' || s[at] == '.' || s[at] == '-'))
            ++at;
        proto::Identifier id;
        if (at == mark || !proto::parse_identifier(s.substr(mark, at - mark), id)) {
            at = mark;
            return fail(mark, tr("argument.id.invalid"));
        }
        const std::string full = std::string(id.ns) + ':' + std::string(id.path);
        const std::string_view unknown = known(full);
        return unknown.empty() || fail(mark, tr(unknown).arg(full), at);
    }

    bool type(ItemArg& out) {
        const u32 from = at;
        if (name([&](const std::string& id) {
                out.item = world::find_item(id);
                return out.item == world::kNoId ? "argument.item.id.invalid" : "";
            }))
            return true;
        at = from;
        out.item = 0;
        if (character('#')) {
            out.is_tag = true;
            return name([&](const std::string& id) {
                return tag_members("minecraft:item", id, out.tag_items) ? "" : "arguments.item.tag.unknown";
            });
        }
        at = from;
        return out.any = character('*');
    }

    // The value behind a '=' or a '~', and what is wrong with it: said behind it.
    template <class Read>
    bool value(std::string_view id, std::string_view malformed, Read&& read) {
        skip();
        const u32 mark = at;
        std::vector<u8> tag;
        Error why;
        if (!parse_nbt(s, at, false, tag, why)) {
            if (static_cast<i64>(mark) > furthest) furthest = mark, best = std::move(why);
            return false;
        }
        // (No deeper than a data pack's files go: the readers call themselves for what lies in what.)
        constexpr nbt::Limits kNested{nbt::kTrusted.quota, 128};
        nbt::Doc doc;
        std::string wrong;
        LootReading r{nullptr, wrong};
        if (doc.parse(tag, nbt::Form::kNameless, kNested) != nbt::Error::kNone)
            r.no("It is nested deeper than this server reads");
        else if (read(r, doc.root()))
            return true;
        return fail(at, tr(malformed).arg(id).arg(wrong));
    }

    bool test(ItemTest::Term& out) {
        const u32 from = at;
        std::string id;
        u32 component = item::kNoComponent;
        const auto component_name = [&](const std::string& what) {
            id = what;
            component = item::find_component(what);
            const bool known = what == kCountId || (component != item::kNoComponent && !item::transient(component));
            return known ? "" : "arguments.item.component.unknown";
        };
        const bool named = name(component_name);
        const u32 behind = at;
        if (named && character('=')) {
            if (id == kCountId) {
                out.kind = ItemTest::Term::kCount;
                return value(id, "arguments.item.component.malformed",
                             [&](LootReading& r, nbt::Tag tag) { return read_bounds(r, tag, true, out.count); });
            }
            out.kind = ItemTest::Term::kExact;
            return value(id, "arguments.item.component.malformed", [&](LootReading& r, nbt::Tag tag) {
                u32 type;
                std::vector<u8> bytes;
                if (!read_component(r, id, tag, type, bytes)) return false;
                out.exact.exact.emplace_back(static_cast<u16>(type), std::move(bytes));
                return true;
            });
        }
        at = from;
        const bool predicate = name([&](const std::string& what) {
            id = what;
            return what == kCountId || component_test_named(what, out.test) ? "" : "arguments.item.predicate.unknown";
        });
        if (predicate && character('~')) {
            out.kind = id == kCountId ? ItemTest::Term::kCount : ItemTest::Term::kTest;
            return value(id, "arguments.item.predicate.malformed", [&](LootReading& r, nbt::Tag tag) {
                return id == kCountId ? read_bounds(r, tag, true, out.count) : read_component_test(r, tag, out.test);
            });
        }
        if (!named) return false;
        at = behind;
        out.kind = component == item::kNoComponent ? ItemTest::Term::kAlways : ItemTest::Term::kTest;
        out.test = {};
        out.test.type = component;  // (kHas)
        return true;
    }
    bool term(ItemTest::Term& out) {
        const u32 from = at;
        if (test(out)) return true;
        at = from;
        if (!character('!')) return false;
        out = {};
        out.inverted = true;
        return test(out);
    }
    bool alternatives(std::vector<ItemTest::Term>& out) {
        if (!term(out.emplace_back())) return false;
        for (;;) {
            const u32 from = at;
            if (!character('|')) return at = from, true;
            if (term(out.emplace_back())) continue;
            out.pop_back();  // (no more of them, then: the line ends in a complaint about what is behind the '|')
            return at = from, true;
        }
    }
};

}  // namespace

bool parse_item_predicate(std::string_view line, u32& cursor, ItemArg& out, Error& err) {
    out = {};
    Parser p{line, cursor};
    if (!p.type(out)) return err = std::move(p.best), false;
    const u32 behind = p.at;
    if (!p.character('[')) return cursor = behind, true;  // (what follows is the next argument's)
    auto tests = std::make_shared<ItemTest>();
    // conditions: a term that is not one ends them, and what is said is about the ']' that is not there, or about what is wrong
    // further along.
    for (u32 from = p.at;; from = p.at) {
        if (!p.alternatives(tests->all.emplace_back())) {
            tests->all.pop_back();
            p.at = from;
            break;
        }
        const u32 end = p.at;
        if (!p.character(',')) {
            p.at = end;
            break;
        }
    }
    if (!p.character(']')) return err = std::move(p.best), false;
    if (!tests->all.empty()) out.tests = std::move(tests);
    cursor = p.at;
    return true;
}

}  // namespace server::cmd
