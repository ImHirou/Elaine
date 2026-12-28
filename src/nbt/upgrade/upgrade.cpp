// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/upgrade/upgrade.hpp"

#include <algorithm>

#include "nbt/ops.hpp"
#include "nbt/upgrade/steps.hpp"
#include "proto/gen/current.hpp"

namespace nbt::upgrade {

const i32 kNow = proto::gen::kWorldVersion;

// ---------------------------------------------------------------------------- what is said

void Said::add(Kind kind, std::string_view what) {
    usize n = std::min(what.size(), kMostName);
    while (n > 0 && n < what.size() && (static_cast<u8>(what[n]) & 0xC0) == 0x80) --n;
    what = what.substr(0, n);
    for (Line& l : lines_)
        if (l.kind == kind && l.what == what) {
            if (l.times != ~0u) ++l.times;
            return;
        }
    if (lines_.size() < kMostLines) lines_.push_back({kind, std::string(what), 1});
}

std::string_view name_of(Said::Kind kind) {
    switch (kind) {
        case Said::Kind::kTooOld: return "version";
        case Said::Kind::kEntity: return "entity";
        case Said::Kind::kBlockEntity: return "block entity";
        case Said::Kind::kText: return "text";
        case Said::Kind::kEffect: return "effect";
        case Said::Kind::kTooMuch: return "too much work";
    }
    return {};
}

// ---------------------------------------------------------------------------- running the chain

namespace {

// What there is in a tag, for the steps that can be left out: the types of all in it, and its names - of things and of entries -
// as bits of a filter. Most of 177 steps are for something that is not there. Fifty chests of 27 stacks with tags among 5000
// blocks, from 1.20.1: 15 ms with it (a laptop beside other work, 2026-12-26), some four times that when every step went through
// every stack.
struct Seen {
    static constexpr u32 kBits = 1024;
    u32 types = 0;
    u64 names[kBits / 64] = {};

    void add(u32 hash) {
        const u32 b = hash % kBits;
        names[b >> 6] |= u64{1} << (b & 63);
    }
    void add(sv name) { add(Tree::Fields::hash_of(name)); }
    void add_entries(const Tree& t) {
        if (!t.fields()) return;
        for (const Tree::Entry& e : t.fields()->all())
            if (e.value) add(e.hash());
    }
    // ...of components: whether one is taken off, whether one has no namespace.
    void add_ids(const Tree& t) {
        if (!t.fields()) return;
        for (const Tree::Entry& e : t.fields()->all()) {
            if (!e.value) continue;
            if (e.name().starts_with(kTakenOff))
                add(kTakenOff);
            else if (lacks_namespace(e.name()))
                add(kNoNamespace);
        }
    }
    bool may_have(sv name) const {
        const u32 b = Tree::Fields::hash_of(name) % kBits;
        return names[b >> 6] >> (b & 63) & 1;
    }
};

// The name a step's `only` is about.
const Tree* id_of(Ref ref, const Tree& t) {
    switch (ref) {
        case Ref::kBlockState: return get(t, "Name");
        case Ref::kEntity:
        case Ref::kBlockEntity:
        case Ref::kItem: return get(t, "id");
        case Ref::kBlockName:
        case Ref::kItemName:
        case Ref::kEntityName:
        case Ref::kGameEvent: return &t;
        default: return nullptr;
    }
}

Seen look_over(Ref ref, Tree& t, i32 key, Work& work, bool* aside = nullptr, Said* said = nullptr) {
    Seen seen;
    const auto on = [](void* self, Ref r, Tree& e) {
        Seen& s = *static_cast<Seen*>(self);
        s.types |= bit(r);
        if (const Tree* const id = id_of(r, e); is_text(id)) {
            if (lacks_namespace(id->str()))
                s.add(namespaced(id->str()));
            else
                s.add(id->str());
        }
        if (r == Ref::kItem) {
            if (const Tree* const tag = get(e, "tag")) s.add_entries(*tag);
        } else if (bit(r) & (bit(Ref::kEntity) | bit(Ref::kBlockEntity) | bit(Ref::kComponents) | bit(Ref::kText))) {
            s.add_entries(e);
            if (r == Ref::kComponents) s.add_ids(e);
        }
    };
    Walk{key, ~0u, on, &seen, work, aside != nullptr, aside, said}.go(ref, t);
    return seen;
}

bool concerns(const Step& step, const Seen& seen) {
    if (!(seen.types & bit(step.ref))) return false;
    const auto may_have = [&](sv name) { return seen.may_have(name); };
    if (!step.holds.empty() && std::ranges::none_of(step.holds, may_have)) return false;
    if (!step.only.empty()) return std::ranges::any_of(step.only, may_have);
    if (step.run == rename_name || step.run == rename_state || step.run == rename_entity)
        return std::ranges::any_of(step.names, [&](const Rename& r) { return seen.may_have(r.from); });
    return true;
}

struct Running {
    const Step& step;
    Said& said;
    bool ran = false;

    void on(Ref ref, Tree& t) {
        if (!step.only.empty()) {
            const Tree* const id = id_of(ref, t);
            if (!is_text(id)) return;
            const sv name = id->str();
            if (std::ranges::find(step.only, name) == step.only.end() &&
                (!lacks_namespace(name) || std::ranges::find(step.only, sv(namespaced(name))) == step.only.end()))
                return;
        }
        step.run(t, step, said);
        ran = true;
    }
};

// What a tag costs that has nothing in it: it is made a Tree and written again, and each step is asked whether it is for it.
constexpr u64 kWorkOfOne = 32;

}  // namespace

bool bring_up(Ref ref, Tree& t, i32 from, Said& said, Work& work) {
    if (from >= kNow) return true;
    work.charge(kWorkOfOne);
    const i32 first = key_of(std::max(from, 0));  // (getRule: every fix whose key is above the version's own)
    const std::span<const Step> all = steps();
    bool aside = false;
    Seen seen = look_over(ref, t, first, work, &aside, &said);
    for (const Step& step : std::ranges::subrange(std::ranges::upper_bound(all, first, {}, &Step::key), all.end())) {
        if (work.left == 0) break;
        if (!work.every && !concerns(step, seen)) continue;
        Running running{step, said};
        Walk{step.changes ? step.key - 1 : step.key, bit(step.ref),
             [](void* self, Ref r, Tree& e) { static_cast<Running*>(self)->on(r, e); }, &running, work}
            .go(ref, t);
        if (!running.ran) continue;
        // These make what was not read before, and it is read now, by the schema of what it is: a name in it gets its namespace,
        // a stack that was a name becomes one. (Vanilla reads anew behind
        // others as well - old-versions.md, "What differs from vanilla".)
        const bool reads = step.run == item_stack_componentization || step.run == unflatten_text_component ||
                           step.run == text_component_hover_and_click_event;
        seen = look_over(ref, t, step.key, work, reads ? &aside : nullptr);
    }
    if (aside) put_back(t);
    return work.left != 0;
}

namespace {

// Is it one its version has? DataFixerUpper reads a tag once, and one it cannot read stays as it is, whatever later versions
// know.
bool readable(const Tree& t, i32 from, bool entity, Said& said) {
    from = std::max(from, 0);
    const Tree* const id = get(t, "id");
    if (!is_text(id)) return false;
    const std::string name = namespaced(id->str());
    if (entity ? has_entity(name, key_of(from)) : has_block_entity(name, key_of(from))) return true;
    said.add(entity ? Said::Kind::kEntity : Said::Kind::kBlockEntity, name);
    return false;
}

}  // namespace

namespace {

// The most costly of the 15457 templates of a hundred packs takes 372 000 (3.5 MB, 43 ms); this is ten times that and more, and
// some four tenths of a second.
constexpr u64 kMostWork = 4'000'000;

bool entity_within(Tree& entity, i32 from, Said& said, Work& work) {
    return from >= kNow || !readable(entity, from, true, said) || bring_up(Ref::kEntity, entity, from, said, work);
}

bool block_entity_within(Tree& entity, i32 from, Said& said, Work& work) {
    if (from >= kNow || !readable(entity, from, false, said)) return true;
    if (!bring_up(Ref::kBlockEntity, entity, from, said, work)) return false;
    // RemoveBlockEntityTagFix, "StructureRemoveBlockEntityTagFix"
    if (from < 4885 && text_or(get(entity, "id")) == "minecraft:bed") entity = Tree();
    return true;
}

// One tag by itself, with all the work there is for a file.
template <class Fn>
bool alone(Said& said, Fn&& fn) {
    Work work{kMostWork};
    if (fn(work)) return true;
    said.add(Said::Kind::kTooMuch, "a tag");
    return false;
}

}  // namespace

bool block_state(Tree& state, i32 from, Said& said) {
    return alone(said, [&](Work& work) { return bring_up(Ref::kBlockState, state, from, said, work); });
}
bool item(Tree& stack, i32 from, Said& said) {
    return alone(said, [&](Work& work) { return bring_up(Ref::kItem, stack, from, said, work); });
}
bool entity(Tree& entity, i32 from, Said& said) {
    return alone(said, [&](Work& work) { return entity_within(entity, from, said, work); });
}
bool block_entity(Tree& entity, i32 from, Said& said) {
    return alone(said, [&](Work& work) { return block_entity_within(entity, from, said, work); });
}

bool in_bytes(What what, std::string_view id, std::span<const u8> tag, i32 from, base::ByteBuf& out) {
    if (tag.empty() || from >= kNow) return false;
    Doc doc;
    if (doc.parse(tag, Form::kNameless, kTrusted) != Error::kNone) return false;
    usize weighs = 0;
    Tree t(doc.root(), weighs);
    const bool lent = !id.empty() && t.type() == kCompound && !get(t, "id");
    if (lent) set(t, "id", text(id));
    Said said;
    const bool done = what == What::kEntity ? entity(t, from, said)
                      : what == What::kBlockEntity
                          ? block_entity(t, from, said)
                          : alone(said, [&](Work& work) { return bring_up(Ref::kText, t, from, said, work); });
    if (!done || !t) return false;
    if (lent) drop(t, "id");
    if (equal(doc.root(), t)) return false;
    Writer(out).root(t.type());
    t.write(out);
    return true;
}

// ---------------------------------------------------------------------------- a template

i32 version_of(Tag structure) {
    const Tag version = structure.type == kCompound ? structure.get("DataVersion") : Tag{};
    return version.numeric() ? version.int_value() : kNoVersion;
}

namespace {

// The entries of a compound but those that `other` writes (true: it has): each as it lies.
template <class Other>
void copy_entries(Tag compound, Writer& w, Other&& other) {
    const ByName names(compound);
    for (const Tag e : compound.entries())
        if (names.kept(e) && !other(e)) w.put_raw(e.name(), e.type, e.bytes());
}

// A list of compounds, each written by `each`. False: it is no such list, and is copied by who asked.
template <class Each>
bool copy_list(Tag all, Writer& w, std::string_view name, Each&& each) {
    if (all.type != kList) return false;
    for (const Tag e : all.elements())
        if (e.type != kCompound) return false;
    w.begin_list(name, all.size() ? kCompound : kEnd, all.size());
    for (const Tag e : all.elements()) each(e);
    return true;
}

struct Template {
    i32 from;
    Said& said;
    Writer& w;
    Work& work;

    // A block or an entity of the template: {pos, state, nbt}. All but its tag stays.
    void part(Tag e, bool entity) {
        copy_entries(e, w, [&](Tag entry) {
            if (entry.name() != "nbt" || entry.type != kCompound) return false;
            if (work.left == 0) return true;  // (nobody reads what is written from here on)
            usize weighs = 0;
            Tree nbt(entry, weighs);
            if (entity)
                entity_within(nbt, from, said, work);
            else
                block_entity_within(nbt, from, said, work);
            if (nbt) {
                w.entry(nbt.type(), "nbt");
                nbt.write(w.buf());
            }
            return true;
        });
        w.end_compound();
    }
    void state(Tag e) {
        if (work.left == 0) return w.end_compound();
        usize weighs = 0;
        Tree state(e, weighs);
        bring_up(Ref::kBlockState, state, from, said, work);
        state.write(w.buf());
    }
    bool palette(Tag all, std::string_view name) {
        return copy_list(all, w, name, [&](Tag e) { state(e); });
    }
    bool palettes(Tag all) {
        if (all.type != kList) return false;
        for (const Tag one : all.elements()) {
            if (one.type != kList) return false;
            for (const Tag e : one.elements())
                if (e.type != kCompound) return false;
        }
        w.begin_list("palettes", all.size() ? kList : kEnd, all.size());
        for (const Tag one : all.elements()) {
            w.begin_list(one.size() ? kCompound : kEnd, one.size());
            for (const Tag e : one.elements()) state(e);
        }
        return true;
    }
};

}  // namespace

bool structure_within(Tag root, i32 from, base::ByteBuf& out, Said& said, Work& work) {
    if (root.type != kCompound || from >= kNow) return false;
    if (from < kOldest) said.add(Said::Kind::kTooOld, std::to_string(from));
    const u32 begun = out.len;
    Writer w(out);
    w.root(kCompound);
    Template t{from, said, w, work};
    copy_entries(root, w, [&](Tag e) {
        const std::string_view name = e.name();
        if (name == "blocks") return copy_list(e, w, name, [&](Tag block) { t.part(block, false); });
        if (name == "entities") return copy_list(e, w, name, [&](Tag entity) { t.part(entity, true); });
        if (name == "palette") return t.palette(e, name);
        if (name == "palettes") return t.palettes(e);
        return name == "DataVersion";
    });
    w.put_int("DataVersion", kNow);
    w.end_compound();
    if (work.left != 0) return true;
    said.add(Said::Kind::kTooMuch, "a template");
    out.len = begun;
    return false;
}

bool structure(Tag root, i32 from, base::ByteBuf& out, Said& said) {
    Work work{kMostWork};
    return structure_within(root, from, out, said, work);
}

}  // namespace nbt::upgrade
