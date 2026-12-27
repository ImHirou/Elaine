// SPDX-License-Identifier: GPL-3.0-or-later
// `advancement/`: the advancements of the jar and of the packs together (docs/conventions/records.md, "Advancements"), as the
// rows tools/mcgen/gen_advancements.py makes of the jar's - numbered by the same rule, laid out by the same arithmetic, each as
// the bytes update_advancements carries. From the 26.3 jar: Advancement, DisplayInfo, AdvancementRequirements, AdvancementRewards
// (their codecs and Advancement.validate), AdvancementTree, TreeNodePosition; what a criterion asks is server/records/asks.cpp's.
//
// It is read by RELOADABLE_REGISTRIES' way: one file that is wrong is a registry that cannot be loaded. An advancement whose
// parent there is not is none of that: it is there, is met and rewarded, and stands in no tree, so that nobody is shown it
// (AdvancementTree.addAll: "Couldn't load advancements").
#include <yyjson.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/recipe_tables.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/wire.hpp"
#include "server/items/jar_loot.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "server/records/advancement_set.hpp"
#include "server/records/recipe_book.hpp"
#include "text/component.hpp"
#include "worldgen/structure.hpp"

namespace server::packs {

namespace {

namespace gen = advancement::gen;
using criteria::Lacks;
constexpr std::string_view kFolder = "advancement", kRecipes = "recipe";
constexpr u32 kNone = advancement::kNone;
constexpr std::string_view kFrames[] = {"task", "challenge", "goal"};  // AdvancementType, by id
constexpr u32 kBackground = 1, kShowToast = 2, kHiddenFlag = 4;        // DisplayInfo.serializeToNetwork

// What a client can be told at once: a packet of 8 MiB, unpacked (CompressionDecoder.MAXIMUM_UNCOMPRESSED_LENGTH). The first of
// them may have all there is in it.
constexpr u64 kMostToTell = (8u << 20) - (64u << 10);
// How many loot tables one reward may draw from: each is a draw of the game's own, and may cost a millisecond or two (LootWork).
constexpr usize kMostTables = 32;
constexpr u32 kNamed = 20;  // how many the log names of what is wrong in the same way

// One file, as it was read.
struct Model {
    std::string id, parent;  // "": a root
    bool shown = false;
    Advancements::Shown texts;
    std::vector<u8> icon;
    bool bare_icon = false;  // ...without the components it has in the file
    std::string background;
    u8 flags = 0;  // gen::kFrame, kHidden, kAnnounced
    u32 wire_flags = 0;
    bool telemetry = false;
    i32 experience = 0;
    Advancements::Gift gift;
    std::vector<std::string> names;  // its criteria, in the order of the file
    std::vector<criteria::Asked> asked;
    std::vector<std::vector<u32>> requirements;  // of each list, its criteria by their places among those
};

// The recipes there are, by name: the jar's lie among the packs', less those that a filter takes. (What is wrong with one of them
// is their reader's to say, which comes behind this one.)
class RecipeNames {
  public:
    explicit RecipeNames(const Reading& r) {
        r.files.each(kRecipes, ".json",
                     [&](std::string id, std::span<const Resources::Resource>) { all_.push_back(std::move(id)); });
        std::sort(all_.begin(), all_.end());
    }
    bool has(std::string_view id) const { return std::binary_search(all_.begin(), all_.end(), id); }

  private:
    std::vector<std::string> all_;
};

// Of packs that touch recipes and no advancement: one of the jar's may ask for a recipe that a filter has taken, and holds it
// (Recipe.LIST_CODEC), so that the registry of recipes cannot be closed. (Else each says so itself as it is read. What one
// gives goes by a key, and need not be there.)
void ask_for_recipes(const Reading& r) {
    namespace table = criteria::table;
    const RecipeNames there(r);
    const item::Recipes& jar = item::Recipes::the_jars();
    std::vector<bool> held(jar.all.size());
    for (usize place = 0; place < std::size(table::kOfRecipe); ++place) held[place] = table::kOfRecipe[place] != table::kNone;
    for (const table::Cond& c : table::kConds)
        if (c.kind == criteria::cond::kRecipe) held[c.a] = true;
    std::string gone;
    u32 n = 0;
    for (usize place = 0; place < held.size(); ++place) {
        if (!held[place] || there.has(jar.all[place].id)) continue;
        if (++n <= kNamed) (gone += gone.empty() ? "" : ", ") += jar.all[place].id;
    }
    if (n > kNamed) gone += ", and " + std::to_string(n - kNamed) + " more";
    if (n) r.problems.wrong(kFolder, "Unbound values in registry ResourceKey[minecraft:root / minecraft:recipe]: [" + gone + "]");
}

// What all files of the kind say, and what the tags hold that they may name, in two words: is it what was read the last time?
// (The jar's are what they are: their names do.)
void print_of(const Reading& r, const Loot& loot, const NamedTags& recipe_tags, u64 (&out)[2]) {
    u64 a = 0xCBF29CE484222325, b = 0x9E3779B97F4A7C15;
    const auto add = [&](std::string_view s) {
        for (const char c : s) {
            a = (a ^ static_cast<u8>(c)) * 0x100000001B3;
            b = (b + static_cast<u8>(c)) * 0xD6E8FEB86659FD93, b ^= b >> 32;
        }
        a = (a ^ 0x100) * 0x100000001B3, b = (b + 0x100) * 0xD6E8FEB86659FD93;
    };
    std::string bytes, why;
    r.files.each(kFolder, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
        add(id);
        if (r.files.own(stack.back())) return add("the jar's");
        if (!r.files.read(stack.back(), bytes, why)) return add("none");
        if (r.files.may().step(bytes.size() / 8)) add(bytes);
    });
    const auto add_tags = [&](const NamedTags& of) {
        for (const NamedTags::One& tag : of.all) {
            if (!r.files.may().step(tag.entries.size() / 8)) return;
            add(tag.name), add({reinterpret_cast<const char*>(tag.entries.data()), tag.entries.size()});
        }
        add("");
    };
    for (const NamedTags& of : loot.tags) add_tags(of);  // (a condition may name one of predicates, or of numbers)
    add_tags(recipe_tags);
    out[0] = a, out[1] = b;
}

// String.hashCode, of UTF-8.
u32 java_hash(std::string_view s) {
    u32 h = 0;
    const auto unit = [&](u32 u) { h = 31 * h + u; };
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        const u32 n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (i + n > s.size()) break;
        u32 code = n == 1 ? c : c & (0x7Fu >> n);
        for (u32 k = 1; k < n; ++k) code = code << 6 | (static_cast<u8>(s[i + k]) & 0x3F);
        i += n;
        if (code < 0x10000) {
            unit(code);
        } else {
            unit(0xD800 + ((code - 0x10000) >> 10));
            unit(0xDC00 + ((code - 0x10000) & 0x3FF));
        }
    }
    return h;
}
u32 hash_of(std::string_view id) {  // Identifier.hashCode: "31 * this.namespace.hashCode() + this.path.hashCode()"
    const usize colon = id.find(':');
    return 31 * java_hash(id.substr(0, colon)) + java_hash(id.substr(colon + 1));
}
u32 spread(u32 h) { return h ^ h >> 16; }  // HashMap.hash

// Identifier.compareTo: the path, then the namespace.
bool before(std::string_view a, std::string_view b) {
    const usize x = a.find(':'), y = b.find(':');
    const int path = a.substr(x + 1).compare(b.substr(y + 1));
    return path ? path < 0 : a.substr(0, x) < b.substr(0, y);
}

// ---------------------------------------------------------------------------- a file

bool read_text(Record& d, std::string_view key, std::vector<u8>& out) {
    if (!d.has(key)) return d.no("No key " + std::string(key));
    base::ByteBuf tag;
    switch (text::transcode(d.tag(key), tag)) {
        case text::Result::kOk: break;
        case text::Result::kUnsupported: return d.no("A text that this server does not read yet: " + std::string(key));
        case text::Result::kInvalid: return d.no("Not a text component: " + std::string(key));
    }
    out.assign(tag.data, tag.data + tag.len);
    return true;
}

// Whether the packs have anything of a kind that nobody here reads yet: what names it is no mistake of theirs.
bool has_unread(const Resources& files) {
    return std::ranges::any_of(kinds(), [&](const Kind& k) { return !k.read() && files.touched(k.folder); });
}

// ItemStackTemplate.CODEC. (Of one with a component that this server cannot read yet, or that may name what it does not, the item
// is shown without any: that is not the pack's mistake.)
bool read_icon(const Reading& r, Record& d, std::vector<u8>& out, bool& plain) {
    const nbt::Tag tag = d.tag("icon");
    if (!tag) return d.no("No key icon");
    base::ByteBuf wire;
    item::Verdict v = item::template_from_nbt(tag, wire);
    if (v != item::Verdict::kOk && tag.type == nbt::kCompound && tag.get("components") &&
        (v == item::Verdict::kUnsupported || has_unread(r.files))) {
        base::ByteBuf bare;
        nbt::Writer w(bare);
        w.root(nbt::kCompound);
        w.put_string_raw("id", tag.get("id").type == nbt::kString ? tag.get("id").str() : std::string_view());
        if (const nbt::Tag count = tag.get("count"); count.numeric()) w.put_int("count", count.as_int());
        w.end_compound();
        nbt::Doc doc;
        wire.clear();
        if (doc.parse({bare.data, bare.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            v = item::template_from_nbt(doc.root(), wire);
        plain = v == item::Verdict::kOk;
    }
    if (v != item::Verdict::kOk) return d.no("Not an item: icon");
    out.assign(wire.data, wire.data + wire.len);
    return true;
}

void read_display(const Reading& r, Record& d, Model& m) {
    m.shown = true;
    if (!read_icon(r, d, m.icon, m.bare_icon) || !read_text(d, "title", m.texts.title) ||
        !read_text(d, "description", m.texts.description))
        return;
    m.background = d.id_or("background", "");
    m.flags = static_cast<u8>(d.one_of_or("frame", kFrames, 0));
    const bool toast = d.flag_or("show_toast", true), announced = d.flag_or("announce_to_chat", true),
               hidden = d.flag_or("hidden", false);
    m.flags |= static_cast<u8>((hidden ? gen::kHidden : 0) | (announced ? gen::kAnnounced : 0));
    m.wire_flags = (m.background.empty() ? 0 : kBackground) | (toast ? kShowToast : 0) | (hidden ? kHiddenFlag : 0);
}

void read_rewards(Record& w, const Library& known, Model& m, Lacks& lacks) {
    m.experience = w.whole_or("experience", 0);
    if (const nbt::Tag loot = w.tag("loot")) {
        std::string why;
        LootReading r{&known, why};
        const bool good = each_of_set(r, loot, LootRegistry::kTable, [&](nbt::Tag t) {
            if (m.gift.loot.size() >= kMostTables)
                return r.no("It gives of more than " + std::to_string(kMostTables) + " tables");
            return read_loot_table(r, t, m.gift.loot.emplace_back());
        });
        if (!good) {
            lacks = {std::move(r.unknown), r.not_here};
            w.no("loot: " + why);
        }
    }
    if (w.has("recipes"))
        for (const Record::Both& one : w.elements("recipes")) {
            std::string id;
            if (!Record::is_id(one.json, id)) return void(w.no("Not a valid resource location: recipes"));
            m.gift.recipes.push_back(std::move(id));
        }
    m.gift.function = w.id_or("function", "");
}

bool read_criteria(const Element& e, criteria::Maker& maker, Model& m, Lacks& lacks, std::string& why) {
    const nbt::Tag all = e.tag.get("criteria");
    const auto no = [&](std::string what) {
        why = std::move(what);
        return false;
    };
    if (all.type != nbt::kCompound) return no(all ? "Not a map: criteria" : "No key criteria");
    if (all.size() == 0) return no("Advancement criteria cannot be empty");
    if (all.size() >= kNone) return no("It has more criteria than this server counts");
    const nbt::ByName kept(all);
    for (const nbt::Tag t : all.entries()) {
        if (!kept.kept(t)) continue;
        std::string name = nbt::to_utf8(t.name());
        if (name.size() > advancement::kMostOfAName) return no("The name of a criterion is longer than a client reads");
        if (!maker.read(t, m.asked.emplace_back(), lacks, why)) return no("criteria." + name + ": " + why);
        m.names.push_back(std::move(name));
    }
    return true;
}

// AdvancementRequirements: lists of criteria, of each of which one is to be met; allOf where the file says none.
bool read_requirements(const Element& e, Model& m, std::string& why) {
    const auto no = [&](std::string what) {
        why = std::move(what);
        return false;
    };
    const u32 n = static_cast<u32>(m.names.size());
    const nbt::Tag all = member(e.json, "requirements") ? e.tag.get("requirements") : nbt::Tag{};
    if (!all) {
        for (u32 c = 0; c < n; ++c) m.requirements.push_back({c});
        return true;
    }
    if (!all.collection()) return no("Not a list: requirements");
    if (all.size() >= kNone) return no("It has more requirements than this server counts");
    std::unordered_map<std::string_view, u32> places;
    for (u32 c = 0; c < n; ++c) places.emplace(m.names[c], c);
    std::vector<bool> named(n);
    std::string unknown, missing;
    for (const nbt::Tag any_of : all.elements()) {
        if (!any_of.collection()) return no("Not a list of lists: requirements");
        // (One of nothing is met by nothing: such an advancement is never done. AdvancementRequirements.validate minds it only
        // where there is no criterion either.)
        std::vector<u32>& mine = m.requirements.emplace_back();
        for (const nbt::Tag t : any_of.elements()) {
            if (t.type != nbt::kString) return no("Not a string: requirements");
            const std::string name = nbt::to_utf8(t.str());
            const auto at = places.find(name);
            if (at == places.end()) {
                unknown += (unknown.empty() ? "" : ", ") + name;
                continue;
            }
            named[at->second] = true;
            mine.push_back(at->second);
        }
    }
    for (u32 c = 0; c < n; ++c)
        if (!named[c]) missing += (missing.empty() ? "" : ", ") + m.names[c];
    if (unknown.empty() && missing.empty()) return true;
    if (missing.size() > 200) missing.resize(200), missing += "...";
    if (unknown.size() > 200) unknown.resize(200), unknown += "...";
    return no("Advancement completion requirements did not exactly match specified criteria. Missing: [" + missing +
              "]. Unknown: [" + unknown + "]");
}

bool read_one(const Reading& r, const Element& e, const Library& known, criteria::Maker& maker, Model& m, Lacks& lacks,
              std::string& why) {
    Record a(r, e, why);
    m.id = e.id;
    m.parent = a.id_or("parent", "");
    m.telemetry = a.flag_or("sends_telemetry_event", false);
    a.within_if_there("display", [&](Record& d) { read_display(r, d, m); });
    a.within_if_there("rewards", [&](Record& w) { read_rewards(w, known, m, lacks); });
    if (!a.good() || !read_criteria(e, maker, m, lacks, why) || !read_requirements(e, m, why)) return false;
    // Advancement.validate
    if (m.parent.empty() && m.shown && m.background.empty()) return a.no("Visible advancement roots must have background");
    if (!m.parent.empty() && !m.background.empty()) return a.no("Only advancement roots can have background");
    // (What it comes to is kept for as long as the server has these packs: some of it once as it was read and once as a row.)
    usize bytes = sizeof(Model) + m.texts.title.size() + m.texts.description.size() + m.icon.size();
    for (const std::string& name : m.names) bytes += 2 * name.size() + sizeof(criteria::Asked) + 64;
    return r.files.may().keep(bytes);
}

// ---------------------------------------------------------------------------- where each is drawn

// net.minecraft.advancements.TreeNodePosition, field for field; every sum is a float's. Nothing here is a call inside a call: a
// tree is as deep as somebody makes it.
class Layout {
  public:
    // `children(node)`: of the tree, in the order of their numbers; `shown(node)`: it has a display.
    template <class Children, class Shown>
    Layout(u32 root, const Children& children, const Shown& shown) {
        struct Next {
            u32 node;
            i32 parent;
        };
        std::vector<Next> next{{root, -1}};
        while (!next.empty()) {
            const Next at = next.back();
            next.pop_back();
            i32 of = at.parent;
            // (addChild: of one that has no display its children are its parent's.)
            if (at.parent < 0 || shown(at.node)) of = add(at.node, at.parent);
            const std::vector<u16>& all = children(at.node);
            for (usize i = all.size(); i-- > 0;) next.push_back({all[i], of});
        }
        first_walk();
        // secondWalk, thirdWalk: whoever stands behind its parent here is below it.
        std::vector<float> sum(places_.size());
        float least = places_[0].y;
        for (usize i = 0; i < places_.size(); ++i) {
            Place& p = places_[i];
            const float mod = p.parent < 0 ? 0.0f : sum[static_cast<usize>(p.parent)];
            p.y += mod;
            sum[i] = mod + p.mod;
            least = std::min(least, p.y);
        }
        if (least < 0.0f)
            for (Place& p : places_) p.y += -least;
    }
    template <class F>
    void each(F&& f) const {  // f(node, x, y)
        for (const Place& p : places_) f(p.node, static_cast<float>(p.x), p.y);
    }

  private:
    struct Place {
        u32 node;
        i32 parent, previous, index;  // (`index`: from one on)
        i32 ancestor, thread = -1;
        i32 x;
        float y = -1.0f, mod = 0.0f, change = 0.0f, shift = 0.0f;
        std::vector<i32> children = {};
    };

    i32 add(u32 node, i32 parent) {
        const i32 at = static_cast<i32>(places_.size());
        if (parent < 0) {
            places_.push_back({node, -1, -1, 1, at, -1, 0});
            return at;
        }
        Place& above = this->at(parent);
        const i32 previous = above.children.empty() ? -1 : above.children.back();
        const i32 index = static_cast<i32>(above.children.size()) + 1, x = above.x + 1;
        above.children.push_back(at);
        places_.push_back({node, parent, previous, index, at, -1, x});
        return at;
    }
    Place& at(i32 i) { return places_[static_cast<usize>(i)]; }

    void first_walk() {
        struct Step {
            i32 place;
            usize child = 0;
            bool walked = false;  // the child it is at has been
            i32 ancestor = -1;    // defaultAncestor
        };
        std::vector<Step> steps{{0}};
        while (!steps.empty()) {
            Step& s = steps.back();
            Place& p = at(s.place);
            if (p.children.empty()) {
                p.y = p.previous >= 0 ? at(p.previous).y + 1.0f : 0.0f;
                steps.pop_back();
                continue;
            }
            if (s.child < p.children.size()) {
                const i32 child = p.children[s.child];
                if (!s.walked) {
                    s.walked = true;
                    steps.push_back({child});
                    continue;
                }
                s.ancestor = apportion(child, s.ancestor < 0 ? child : s.ancestor);
                s.walked = false, ++s.child;
                continue;
            }
            execute_shifts(p);
            const float middle = (at(p.children.front()).y + at(p.children.back()).y) / 2.0f;
            if (p.previous >= 0) {
                p.y = at(p.previous).y + 1.0f;
                p.mod = p.y - middle;
            } else {
                p.y = middle;
            }
            steps.pop_back();
        }
    }
    void execute_shifts(const Place& p) {
        float shift = 0.0f, change = 0.0f;
        for (usize i = p.children.size(); i-- > 0;) {
            Place& child = at(p.children[i]);
            child.y += shift;
            child.mod += shift;
            change += child.change;
            shift += child.shift + change;
        }
    }
    i32 previous_or_thread(i32 i) {
        const Place& p = at(i);
        return p.thread >= 0 ? p.thread : p.children.empty() ? -1 : p.children.front();
    }
    i32 next_or_thread(i32 i) {
        const Place& p = at(i);
        return p.thread >= 0 ? p.thread : p.children.empty() ? -1 : p.children.back();
    }
    i32 apportion(i32 me, i32 default_ancestor) {
        if (at(me).previous < 0) return default_ancestor;
        i32 vir = me, vor = me, vil = at(me).previous, vol = at(at(me).parent).children[0];
        float sir = at(me).mod, sor = at(me).mod, sil = at(vil).mod, sol = at(vol).mod;
        while (next_or_thread(vil) >= 0 && previous_or_thread(vir) >= 0) {
            vil = next_or_thread(vil), vir = previous_or_thread(vir);
            vol = previous_or_thread(vol), vor = next_or_thread(vor);
            at(vor).ancestor = me;
            const float shift = (at(vil).y + sil) - (at(vir).y + sir) + 1.0f;
            if (shift > 0.0f) {
                // getAncestor: "other.parent.children.contains(this.ancestor) ? this.ancestor : defaultAncestor"
                const i32 of = at(vil).ancestor;
                move_subtree(at(of).parent == at(me).parent ? of : default_ancestor, me, shift);
                sir += shift, sor += shift;
            }
            sil += at(vil).mod, sir += at(vir).mod;
            sol += at(vol).mod, sor += at(vor).mod;
        }
        if (next_or_thread(vil) >= 0 && next_or_thread(vor) < 0) {
            at(vor).thread = next_or_thread(vil);
            at(vor).mod += sil - sor;
        } else {
            if (previous_or_thread(vir) >= 0 && previous_or_thread(vol) < 0) {
                at(vol).thread = previous_or_thread(vir);
                at(vol).mod += sir - sol;
            }
            default_ancestor = me;
        }
        return default_ancestor;
    }
    void move_subtree(i32 left, i32 right, float shift) {
        const float subtrees = static_cast<float>(at(right).index - at(left).index);
        if (subtrees != 0.0f) {
            at(right).change -= shift / subtrees;
            at(left).change += shift / subtrees;
        }
        at(right).shift += shift;
        at(right).y += shift;
        at(right).mod += shift;
    }

    std::vector<Place> places_;
};

// ---------------------------------------------------------------------------- all of them

u8* put_all(u8* p, std::span<const u8> bytes) { return bytes.empty() ? p : proto::put_bytes(p, bytes.data(), bytes.size()); }

// ClientboundUpdateAdvancementsPacket$PositionedAdvancement.STREAM_CODEC
void put_wire(const Model& m, float x, float y, std::vector<u8>& out) {
    usize bound = proto::str_bound(m.id) + 1 + proto::str_bound(m.parent) + 1 + m.texts.title.size() +
                  m.texts.description.size() + m.icon.size() + 2 * proto::kVarIntMaxBytes + 4 + proto::str_bound(m.background) +
                  1 + 8;
    for (const std::vector<u32>& any_of : m.requirements) {
        bound += proto::kVarIntMaxBytes;
        for (const u32 c : any_of) bound += proto::str_bound(m.names[c]);
    }
    const usize at = out.size();
    out.resize(at + bound);
    u8* p = proto::put_str(out.data() + at, m.id);
    p = proto::put_bool(p, !m.parent.empty());
    if (!m.parent.empty()) p = proto::put_str(p, m.parent);
    p = proto::put_bool(p, m.shown);
    if (m.shown) {
        p = put_all(put_all(put_all(p, m.texts.title), m.texts.description), m.icon);
        p = proto::put_be32(proto::put_varint(p, m.flags & gen::kFrame), m.wire_flags);
        if (!m.background.empty()) p = proto::put_str(p, m.background);
    }
    p = proto::put_varint(p, static_cast<u32>(m.requirements.size()));
    for (const std::vector<u32>& any_of : m.requirements) {
        p = proto::put_varint(p, static_cast<u32>(any_of.size()));
        for (const u32 c : any_of) p = proto::put_str(p, m.names[c]);
    }
    p = proto::put_bool(p, m.telemetry);
    p = proto::put_f32(proto::put_f32(p, x), y);
    out.resize(static_cast<usize>(p - out.data()));
}

// Rows of what was read. False, with `why`: they are more than can be.
bool put_together(std::vector<Model>&& all, criteria::Maker& maker, Advancements& out, std::string& why) {
    const auto no = [&](std::string what) {
        why = std::move(what);
        return false;
    };
    usize criteria = 0;
    for (const Model& m : all) criteria += m.names.size();
    if (all.size() >= kNone || criteria >= kNone)
        return no("There are " + std::to_string(all.size()) + " advancements with " + std::to_string(criteria) +
                  " criteria: this server counts to 65534 of either");
    // Those that have a display first, each half by its id (tools/mcgen/advancement_data.py).
    std::sort(all.begin(), all.end(),
              [](const Model& a, const Model& b) { return a.shown != b.shown ? a.shown : before(a.id, b.id); });
    const u32 n = static_cast<u32>(all.size());
    std::vector<u16> by_id(n);
    for (u32 a = 0; a < n; ++a) by_id[a] = static_cast<u16>(a);
    std::sort(by_id.begin(), by_id.end(), [&](u16 a, u16 b) { return before(all[a].id, all[b].id); });
    std::vector<u16> rank(n);
    for (u32 i = 0; i < n; ++i) rank[by_id[i]] = static_cast<u16>(i);
    const auto find = [&](std::string_view id) -> u32 {
        const auto at = std::lower_bound(by_id.begin(), by_id.end(), id,
                                         [&](u16 a, std::string_view wanted) { return before(all[a].id, wanted); });
        return at != by_id.end() && all[*at].id == id ? *at : kNone;
    };

    // ---- the trees. Whoever comes back to itself, or to one that there is not, is in none.
    std::vector<std::vector<u16>> children(n);
    std::vector<u16> parent(n, static_cast<u16>(kNone)), roots;
    for (u32 a = 0; a < n; ++a) {
        if (all[a].parent.empty()) {
            roots.push_back(static_cast<u16>(a));
        } else if (const u32 above = find(all[a].parent); above != kNone) {
            parent[a] = static_cast<u16>(above);
            children[above].push_back(static_cast<u16>(a));
        }
    }
    u32 buckets = 16;  // (rootsToUpdate, as large as it is with all of them in it)
    while (roots.size() * 4 > usize{3} * buckets) buckets *= 2;
    std::sort(roots.begin(), roots.end(), [&](u16 a, u16 b) {
        const u32 x = spread(hash_of(all[a].id)) & (buckets - 1), y = spread(hash_of(all[b].id)) & (buckets - 1);
        return std::pair(x, a) < std::pair(y, b);
    });
    std::vector<u16> root_of(n, static_cast<u16>(kNone)), place(n), below(n);
    std::vector<std::pair<float, float>> drawn(n);
    for (u32 t = 0; t < roots.size(); ++t) {
        const u32 begin = static_cast<u32>(out.tree.size());
        std::vector<u16> next{roots[t]};
        while (!next.empty()) {
            const u16 a = next.back();
            next.pop_back();
            place[a] = static_cast<u16>(out.tree.size()), root_of[a] = static_cast<u16>(t);
            out.tree.push_back(a);
            next.insert(next.end(), children[a].rbegin(), children[a].rend());
        }
        out.roots.push_back({roots[t], static_cast<u16>(begin), static_cast<u16>(out.tree.size())});
        if (!all[roots[t]].shown)
            continue;  // AdvancementTree.repositionNodes: "if (root.holder().value().display().isPresent())"
        Layout(
            roots[t], [&](u32 a) -> const std::vector<u16>& { return children[a]; }, [&](u32 a) { return all[a].shown; })
            .each([&](u32 a, float x, float y) { drawn[a] = {x, y}; });
    }
    for (usize i = out.tree.size(); i-- > 0;)
        if (const u16 a = out.tree[i]; parent[a] != kNone) below[parent[a]] = static_cast<u16>(below[parent[a]] + 1 + below[a]);
    if (out.tree.size() != n) {
        std::string lost;
        u32 count = 0;
        for (u32 a = 0; a < n; ++a) {
            if (root_of[a] != kNone) continue;
            parent[a] = static_cast<u16>(kNone);
            if (++count <= 10) lost += (lost.empty() ? "" : ", ") + all[a].id;
        }
        LOG_ERROR("Couldn't load advancements: [%s%s]", lost.c_str(), count > 10 ? ", ..." : "");
    }
    LOG_INFO("Loaded %zu advancements", out.tree.size());

    // ---- the rows
    std::vector<criteria::Asked> asked;
    std::vector<u32> hashes;
    std::vector<u16> ranks;
    std::map<std::string, u16> distinct;
    for (Model& m : all)
        for (const std::string& name : m.names) distinct.emplace(name, 0);
    for (auto& [name, at] : distinct) at = static_cast<u16>(out.distinct.size()), out.distinct.push_back(name);
    out.of_jar.assign(advancement::kCriteria, static_cast<u16>(kNone));
    const advancement::Tables* const mine = std::exchange(advancement::t_tables, &advancement::kOwn);
    u64 told = 0;
    for (u32 a = 0; a < n; ++a) {
        Model& m = all[a];
        const u32 first = static_cast<u32>(asked.size()), count = static_cast<u32>(m.names.size());
        gen::Row row{};
        row.bytes = static_cast<u32>(out.bytes.size());
        row.hash = spread(hash_of(m.id));
        row.experience = m.experience;
        row.first = static_cast<u16>(first), row.criteria = static_cast<u16>(count);
        row.parent = parent[a], row.place = place[a], row.below = below[a], row.root = root_of[a];
        row.requirements = static_cast<u16>(m.requirements.size());
        row.flags = m.flags;
        if (count <= 64) {
            row.requirement = static_cast<u32>(out.requirements.size());
            for (const std::vector<u32>& any_of : m.requirements) {
                u64 bits = 0;
                for (const u32 c : any_of) bits |= 1ull << c;
                out.requirements.push_back(bits);
            }
        } else {
            row.flags |= gen::kWide;
            row.requirement = static_cast<u32>(out.lists.size());
            for (const std::vector<u32>& any_of : m.requirements) {
                out.lists.push_back(static_cast<u32>(out.members.size()));
                for (const u32 c : any_of) out.members.push_back(static_cast<u16>(first + c));
            }
            out.lists.push_back(static_cast<u32>(out.members.size()));
        }
        row.gives = static_cast<u16>(kNone);
        if (!m.gift.loot.empty() || !m.gift.recipes.empty() || !m.gift.function.empty()) {
            row.gives = static_cast<u16>(out.gifts.size());
            out.gifts.push_back(std::move(m.gift));
        }
        put_wire(m, drawn[a].first, drawn[a].second, out.bytes);
        told += proto::str_bound(m.id) + proto::kVarIntMaxBytes;
        out.rows.push_back(row);
        if (m.shown) out.displays.push_back(std::move(m.texts));

        const u32 jar = advancement::find(m.id), hash = hash_of(m.id);
        for (u32 c = 0; c < count; ++c) {
            told += proto::str_bound(m.names[c]) + 1 + 8;
            const u32 its = jar == kNone ? kNone : advancement::criterion(jar, m.names[c]);
            if (its != kNone) out.of_jar[its] = static_cast<u16>(first + c);
            out.jar_of.push_back(static_cast<u16>(its));
            out.advancement_of.push_back(static_cast<u16>(a));
            out.trigger_of.push_back(m.asked[c].trigger);
            out.name_of.push_back(distinct.find(m.names[c])->second);
            hashes.push_back(31 * hash + java_hash(m.names[c]));
            ranks.push_back(rank[a]);
            asked.push_back(std::move(m.asked[c]));
        }
    }
    advancement::t_tables = mine;
    gen::Row end{};
    end.bytes = static_cast<u32>(out.bytes.size());
    end.requirement = static_cast<u32>(out.requirements.size());
    end.first = static_cast<u16>(criteria);
    end.parent = end.gives = static_cast<u16>(kNone);
    out.rows.push_back(end);
    if (told + out.bytes.size() > kMostToTell)
        return no("All advancements together are " + std::to_string((told + out.bytes.size()) >> 10) +
                  " KiB: more than a client can be told at once");
    const auto number = [&](std::string_view id, const std::string* criterion) -> u32 {
        const u32 a = find(id);
        if (a == kNone) return criteria::kNobody;
        if (!criterion) return a;
        const std::vector<std::string>& names = all[a].names;
        const auto at = std::find(names.begin(), names.end(), *criterion);
        return at == names.end() ? criteria::kNobody : out.rows[a].first + static_cast<u32>(at - names.begin());
    };
    if (!maker.finish(std::move(asked), hashes, ranks, out.asks, why, number)) return false;
    out.by_id = std::move(by_id);  // (behind the last who asks `find`)

    out.names.assign(out.distinct.begin(), out.distinct.end());
    advancement::Tables& t = out.tables;
    t.count = n, t.criteria = static_cast<u32>(criteria), t.trees = static_cast<u32>(out.roots.size());
    t.shown = static_cast<u32>(out.displays.size());
    t.rows = out.rows.data(), t.bytes = out.bytes.data(), t.requirements = out.requirements.data();
    t.lists = out.lists.data(), t.members = out.members.data();
    t.tree = out.tree.data(), t.roots = out.roots.data(), t.by_id = out.by_id.data();
    t.advancement_of = out.advancement_of.data(), t.trigger_of = out.trigger_of.data(), t.name_of = out.name_of.data();
    t.names = out.names.data();
    t.asks = &out.asks.rows;
    t.packs = &out;
    return true;
}

}  // namespace

// (Behind the loot tables and the predicates, which `out` has by now: a condition and a reward may name one.)
void read_advancements(const Reading& r, Library& out) {
    // (Of advancements nobody can name a tag. What one of those misses is a mistake like any other's.)
    const NamedTags recipe_tags = read_named_tags(r, kRecipes);
    read_named_tags(r, kFolder);
    if (!r.wants(kFolder)) {
        if (r.wants(kRecipes)) ask_for_recipes(r);
        return;
    }
    const RecipeNames recipes(r);
    u64 print[2];
    print_of(r, *out.loot, recipe_tags, print);
    if (r.files.may().over()) return;
    // The same files as the last time make the same rows, if what they name is there still: whoever has them keeps them, and
    // nobody is told anything.
    if (const Advancements* const last = r.last ? r.last->advancements.get() : nullptr;
        last && !last->names_conditions && std::equal(std::begin(print), std::end(print), last->print) &&
        r.changed_tags == r.last->tags.get() &&
        std::all_of(last->recipes_named.begin(), last->recipes_named.end(), [&](const auto& id) { return recipes.has(id); }) &&
        std::all_of(last->tables_named.begin(), last->tables_named.end(),
                    [&](const auto& id) { return loot_name_there(&out, LootRegistry::kTable, id); })) {
        out.advancements = r.last->advancements;
        return;
    }
    auto made = std::make_shared<Advancements>();
    std::copy(std::begin(print), std::end(print), made->print);
    // What names an entry or a tag that a pack brings and nobody reads yet is no mistake of the pack's, and no reload fails of
    // it: it is left out, and the log says so. (There is less of this with each kind that gets a reader, and in the end none.)
    const auto not_read_yet = [&](const Lacks& lacks) {
        const std::string_view file = lacks.file;
        const usize space = file.find('/');
        if (lacks.not_here || space == std::string_view::npos) return lacks.not_here;
        bool read = false;
        const std::string_view path = file.substr(space + 1);
        return kind_of(path, nullptr, nullptr, &read) && !read && !r.files.stack(file.substr(0, space), path).empty();
    };
    // (The log names so many of a sort, and says how many there are: a pack has thousands, and a reload comes often.)
    u32 left = 0, bare = 0, nowhere = 0;
    criteria::Maker maker(
        &out, r.files.may(), [](const void* ctx, std::string_view id) { return static_cast<const RecipeNames*>(ctx)->has(id); },
        &recipes, &recipe_tags);
    std::vector<Model> all;
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Model m;
        Lacks lacks;
        const bool good = read_one(r, e, out, maker, m, lacks, why);
        const std::vector<u32> never = maker.structures_not_kept();  // (of this one, whatever becomes of it)
        if (!good) {
            if (!not_read_yet(lacks)) return false;
            if (++left <= kNamed) LOG_WARN("The advancement %s is left out: %s", m.id.c_str(), why.c_str());
            return true;
        }
        if (m.bare_icon && ++bare <= kNamed)
            LOG_WARN("The icon of the advancement %s has a component that this server does not read yet: it is shown without",
                     m.id.c_str());
        if (!never.empty() && !e.own && ++nowhere <= kNamed)
            LOG_WARN(
                "The advancement %s asks whether somebody is in %s: this server keeps nothing of where that is yet, and says no",
                m.id.c_str(), std::string(worldgen::structure_name(never[0])).c_str());
        all.push_back(std::move(m));
        return true;
    });
    if (left) LOG_WARN("%u advancements of data packs name what this server does not read yet, and are left out", left);
    if (bare > kNamed) LOG_WARN("%u advancements have an icon that is shown without its components", bare);
    if (nowhere > kNamed) LOG_WARN("%u advancements ask for structures of which this server keeps nothing yet", nowhere);
    if (r.files.may().over()) return;
    for (const Model& m : all) {
        for (const LootTable& t : m.gift.loot)
            if (!t.name.empty())
                made->tables_named.push_back(t.name);
            else
                made->names_conditions = true;  // (it may)
        for (const criteria::Asked& c : m.asked)
            made->recipes_named.insert(made->recipes_named.end(), c.recipes.begin(), c.recipes.end());
    }
    made->names_conditions |= maker.names_conditions();
    made->tables_named.insert(made->tables_named.end(), maker.tables_named().begin(), maker.tables_named().end());
    for (std::vector<std::string>* names : {&made->tables_named, &made->recipes_named}) {
        std::sort(names->begin(), names->end());
        names->erase(std::unique(names->begin(), names->end()), names->end());
    }
    std::string why;
    if (!put_together(std::move(all), maker, *made, why)) return r.problems.wrong(kFolder, why);
    out.advancements = std::move(made);
}

}  // namespace server::packs
