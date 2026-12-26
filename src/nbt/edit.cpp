// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/edit.hpp"

#include <algorithm>
#include <cstring>

#include "nbt/snbt.hpp"

namespace nbt {

namespace {

using PathNode = Path::Node;

// IndexedElementNode: "actualIndex = index < 0 ? size + index : index"; -1 for one that is not in it.
i64 element_at(i32 index, u32 size) {
    const i64 at = index < 0 ? i64{size} + index : i64{index};
    return at >= 0 && at < i64{size} ? at : -1;
}

// NumericTag.byteValue, intValue, longValue: a number made what an array's are.
void store_number(Type array, Tag n, u8* to) {
    if (array == kByteArray)
        *to = static_cast<u8>(n.byte_value());
    else if (array == kIntArray)
        store_be32(to, static_cast<u32>(n.int_value()));
    else
        store_be64(to, static_cast<u64>(n.long_value()));
}

}  // namespace

bool too_deep(Tag tag, u32 depth) {
    if (depth >= 512) return true;
    if (tag.type == kCompound) {
        for (const Tag e : tag.entries())
            if (too_deep(e, depth + 1)) return true;
    } else if (tag.type == kList) {
        for (const Tag e : tag.elements()) {
            if (too_deep(e, depth + 1)) return true;
            if (e.flat) break;  // (numbers: one is as deep as the next)
        }
    }
    return false;
}

std::string said_of(Tag tag) {
    constexpr usize kMost = 32000;  // (a string of a tag holds 65535 bytes, and an error names one tag)
    std::string s;
    print_snbt(tag, s);
    if (s.size() <= kMost) return s;
    usize end = kMost;
    while (end > 0 && (static_cast<u8>(s[end]) & 0xC0) == 0x80) --end;
    s.resize(end);
    return s += "...";
}

void Edit::begin(Tree& root, usize weighs, usize most) {
    DCHECK(root.type() == kCompound);
    root_ = &root;
    weighed_ = weighs_ = weighs;
    most_ = most;
}

std::string Edit::words() const {
    if (about_.len == 0) return words_;
    Doc doc;
    return doc.parse({about_.data, about_.len}, Form::kNameless, kTrusted) == Error::kNone ? said_of(doc.root()) : std::string();
}

i32 Edit::fail(Fault why, i32 index) {
    fault_ = why;
    index_ = index;
    return 0;
}

i32 Edit::about(Fault why, const Tree& tag) {
    Writer(about_).root(tag.type());
    tag.write(about_);
    return fail(why);
}

bool Edit::grow(usize more, usize less) {
    weighs_ += more - less;
    if (LIKELY(more <= less || weighs_ <= most_)) return true;
    fail(Fault::kTooLarge);
    return false;
}

i32 Edit::done(i32 changed) {
    if (LIKELY(fault_ == Fault::kNone)) return changed;
    if (fault_ != Fault::kTooLarge) return 0;
    for (; !steps_.empty(); steps_.pop_back()) {
        Step& s = steps_.back();
        if (s.kind == Step::kNumber) {
            std::memcpy(s.in, s.was.number_bytes(), kFixedSize[s.was.type()]);
        } else if (s.of == kList) {
            Tree::Items& row = *static_cast<Tree::Items*>(s.in);
            if (s.kind == Step::kAdded)
                row.take(s.at, s.n, nullptr);
            else
                row.at[s.at] = std::move(s.was);
        } else {
            Tree::Fields& row = *static_cast<Tree::Fields*>(s.in);
            if (s.kind == Step::kAdded)
                row.pop();  // (one at a time, and each was the last)
            else
                row.at[s.at].value = std::move(s.was);
        }
    }
    weighs_ = weighed_;
    touched_ = false;
    return 0;
}

// An entry or an element that is there becomes the value.
bool Edit::replace(const Spot& at, Tag with) {
    usize weighs = 0;
    Tree value(with, weighs);
    if (!grow(weighs, at.tag->weight())) return false;
    steps_.push_back({Step::kPut, at.of, at.in, at.at, 1, std::move(*at.tag)});
    *at.tag = std::move(value);
    return touched_ = true;
}

// CompoundTag.put of a name that is not there, ListTag.add.
bool Edit::add(Tree& parent, std::string_view name, Tree&& value, usize weighs, std::vector<Spot>* out) {
    const bool list = parent.type() == kList;
    if (!grow(weighs + (list ? Tree::kWrap : Tree::of_name(name)), 0)) return false;
    Spot at;
    at.of = parent.type();
    if (list) {
        Tree::Items& row = parent.own_items();
        at.in = &row, at.at = row.size;
        at.tag = row.open(row.size, 1);
        *at.tag = std::move(value);
    } else {
        Tree::Fields& row = parent.own_fields();
        at.in = &row, at.at = row.add(name, std::move(value));
        at.tag = &row.at[at.at].value;
    }
    steps_.push_back({Step::kAdded, at.of, at.in, at.at, 1, Tree()});
    if (out) out->push_back(at);
    return touched_ = true;
}

bool Edit::add(Tree& parent, std::string_view name, Tag value, std::vector<Spot>* out) {
    usize weighs = 0;
    Tree made(value, weighs);
    return add(parent, name, std::move(made), weighs, out);
}

// The array, with these numbers in the place of `gone` of its own from `at` on.
bool Edit::put_numbers(const Spot& array, u32 at, u32 gone, const std::vector<Tag>& numbers) {
    const Tree& had = *array.tag;
    const Type type = had.type();
    const usize wide = kFixedSize[had.element_type()];
    const u32 size = had.size(), more = static_cast<u32>(numbers.size());
    if (!grow(more * wide, gone * wide)) return false;
    Tree now = Tree::array(type, size - gone + more);
    u8* to = now.numbers();
    std::memcpy(to, had.numbers(), at * wide);
    to += at * wide;
    for (const Tag n : numbers) store_number(type, n, to), to += wide;
    std::memcpy(to, had.numbers() + (at + gone) * wide, (size - at - gone) * wide);
    steps_.push_back({Step::kPut, array.of, array.in, array.at, 1, std::move(*array.tag)});
    *array.tag = std::move(now);
    return touched_ = true;
}

bool Edit::step(const PathNode& node, const Spot& parent, Type make, std::vector<Spot>& out) {
    const usize before = out.size();
    const Pattern pattern(node);
    look(node, pattern.tag, parent, loose_, out);
    if (out.size() != before) return true;
    Tree& tag = *parent.tag;
    switch (node.kind) {
        case PathNode::kChild:
            if (tag.type() != kCompound) return true;
            return add(tag, node.name, Tree::empty(make), make == kList ? 5 : 1, &out);
        case PathNode::kMatchObject:  // ("tag == null": one that is there and holds something else is not found)
            if (tag.type() != kCompound || tag.get(node.name)) return true;
            return add(tag, node.name, pattern.tag, &out);
        case PathNode::kAll:
            // (An array that is empty takes what is made for none: it is a compound or a list, and addTag says no.)
            if (tag.type() != kList) return true;
            return add(tag, {}, Tree::empty(make), make == kList ? 5 : 1, &out);
        case PathNode::kMatchElement:
            if (tag.type() != kList) return true;
            return add(tag, {}, pattern.tag, &out);
        case PathNode::kMatchRoot:
        case PathNode::kIndex: return true;
    }
    return true;
}

// Each node but the last, with what the one behind it stands in made where there is nothing (createPreferredParentTag).
bool Edit::parents(const Path& path, std::vector<Spot>& out) {
    out.assign(1, {root_, nullptr, kEnd, 0});
    std::vector<Spot> next;
    for (usize i = 0; i + 1 < path.nodes.size(); ++i) {
        const PathNode& behind = path.nodes[i + 1];
        const bool in_list =
            behind.kind == PathNode::kIndex || behind.kind == PathNode::kAll || behind.kind == PathNode::kMatchElement;
        next.clear();
        for (const Spot& s : out)
            if (!step(path.nodes[i], s, in_list ? kList : kCompound, next)) return false;
        if (next.empty()) {
            words_ = path.text.substr(0, path.nodes[i].end);
            return fail(Fault::kNothingFound), false;
        }
        out.swap(next);
    }
    return true;
}

i32 Edit::set_in(const PathNode& node, const Spot& parent, Tag value) {
    Tree& tag = *parent.tag;
    const Type type = tag.type();
    switch (node.kind) {
        case PathNode::kChild:
        case PathNode::kMatchObject: {
            if (type != kCompound) return 0;
            Tree::Fields& all = tag.own_fields();
            const u32 at = all.find(node.name);
            if (at == Tree::Fields::kNone)  // (setTag asks the predicate of null)
                return node.kind == PathNode::kChild && add(tag, node.name, value) ? 1 : 0;
            Tree& had = all.at[at].value;
            if (node.kind == PathNode::kMatchObject && !matches(Pattern(node).tag, had, true)) return 0;
            return equal(value, had) ? 0 : replace({&had, &all, kCompound, at}, value);
        }
        case PathNode::kMatchRoot: return 0;
        case PathNode::kIndex: {
            if (!tag.collection()) return 0;
            const i64 at = element_at(node.index, tag.size());
            if (at < 0) return 0;
            const u32 i = static_cast<u32>(at);
            if (type == kList) {
                Tree::Items& all = tag.own_items();
                return equal(value, all.at[i]) ? 0 : replace({&all.at[i], &all, kList, i}, value);
            }
            // (A byte of 1 is no int of 1 (Tag.equals): the array takes it, and is as it was, and one was changed.)
            u8* const p = tag.numbers() + usize{i} * kFixedSize[tag.element_type()];
            Tree was = Tree::number(tag.element_type(), p);
            if (!value.numeric() || equal(value, was)) return 0;
            store_number(type, value, p);
            steps_.push_back({Step::kNumber, kEnd, p, 0, 1, std::move(was)});
            touched_ = true;
            return 1;
        }
        case PathNode::kAll: {
            if (!tag.collection()) return 0;
            const u32 size = tag.size();
            if (size == 0) {  // "list.addTag(0, toAdd.get()); return 1;" - whether or not it took it
                if (type == kList) return add(tag, {}, value);
                return !value.numeric() || put_numbers(parent, 0, 0, {value});
            }
            if (type == kList) {
                Tree::Items& all = tag.own_items();
                i32 changed = 0;
                for (u32 i = 0; i < size; ++i) {
                    if (equal(value, all.at[i])) continue;
                    if (!replace({&all.at[i], &all, kList, i}, value)) return 0;
                    ++changed;
                }
                return changed;
            }
            const Type of = tag.element_type();
            const usize wide = kFixedSize[of];
            u32 same = 0;
            if (value.type == of)
                for (u32 i = 0; i < size; ++i) same += std::memcmp(value.payload(), tag.numbers() + i * wide, wide) == 0;
            if (same == size) return 0;
            // "list.clear(); if (!list.addTag(0, newValue)) return 0;": an array that takes no such thing is empty now.
            if (!value.numeric()) return put_numbers(parent, 0, size, {}), 0;
            Tree now = Tree::array(type, size);
            for (u32 i = 0; i < size; ++i) store_number(type, value, now.numbers() + i * wide);
            steps_.push_back({Step::kPut, parent.of, parent.in, parent.at, 1, std::move(tag)});
            tag = std::move(now);
            touched_ = true;
            return static_cast<i32>(size - same);
        }
        case PathNode::kMatchElement: {
            if (type != kList) return 0;
            if (tag.size() == 0) return add(tag, {}, value);
            const Pattern pattern(node);
            Tree::Items& all = tag.own_items();
            i32 changed = 0;
            for (u32 i = 0; i < all.size; ++i) {
                if (!matches(pattern.tag, all.at[i], true) || equal(value, all.at[i])) continue;
                if (!replace({&all.at[i], &all, kList, i}, value)) return 0;
                ++changed;
            }
            return changed;
        }
    }
    return 0;
}

i32 Edit::set(const Path& path, Tag value) {
    if (too_deep(value, static_cast<u32>(path.nodes.size()))) return fail(Fault::kTooDeep);
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Spot> in;
    if (!parents(path, in)) return done(0);
    i32 n = 0;
    for (const Spot& parent : in) {
        n = static_cast<i32>(static_cast<u32>(n) + static_cast<u32>(set_in(path.nodes.back(), parent, value)));
        if (fault_ != Fault::kNone) break;
    }
    return done(n);
}

i32 Edit::insert(const Path& path, i32 index, const std::vector<Tag>& values) {
    for (const Tag v : values)
        if (too_deep(v, static_cast<u32>(path.nodes.size()))) return fail(Fault::kTooDeep);
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Spot> in, targets;
    if (!parents(path, in)) return done(0);
    for (const Spot& parent : in)  // getOrCreate(target, ListTag::new)
        if (!step(path.nodes.back(), parent, kList, targets)) return done(0);
    i32 modified = 0;
    for (const Spot& target : targets) {
        Tree& tag = *target.tag;
        if (!tag.collection()) return about(Fault::kExpectedList, tag);
        const bool list = tag.type() == kList;
        const i64 size = tag.size();
        // "index < 0 ? targetList.size() + index + 1 : index", and one more for each that went in
        const i64 at = index < 0 ? size + index + 1 : i64{index};
        std::vector<Tag> fresh;
        for (const Tag v : values)
            if (list || v.numeric()) fresh.push_back(v);  // (addTag: false)
        if (fresh.empty()) continue;
        if (at < 0 || at > size) return done(fail(Fault::kInvalidIndex, static_cast<i32>(at)));
        if (list) {
            Tree::Items& row = tag.own_items();
            const u32 from = static_cast<u32>(at), n = static_cast<u32>(fresh.size());
            row.open(from, n);
            steps_.push_back({Step::kAdded, kList, &row, from, n, Tree()});
            touched_ = true;
            for (u32 i = 0; i < n; ++i) {
                usize weighs = Tree::kWrap;
                row.at[from + i] = Tree(fresh[i], weighs);
                if (!grow(weighs, 0)) return done(0);
            }
        } else if (!put_numbers(target, static_cast<u32>(at), 0, fresh)) {
            return done(0);
        }
        ++modified;
    }
    return modified;
}

// CompoundTag.merge: entry by entry - compounds that both have are merged in turn, anything else is replaced.
bool Edit::lay_over(Tree& into, Tag from, bool& changed) {
    const ByName theirs(from);
    Tree::Fields& all = into.own_fields();
    for (const Tag e : from.entries()) {
        if (!theirs.kept(e)) continue;
        const u32 at = all.find(e.name());
        if (at == Tree::Fields::kNone) {
            if (!add(into, e.name(), e)) return false;
            changed = true;
        } else if (Tree& had = all.at[at].value; e.type == kCompound && had.type() == kCompound) {
            if (!lay_over(had, e, changed)) return false;
        } else if (!equal(e, had)) {
            if (!replace({&had, &all, kCompound, at}, e)) return false;
            changed = true;
        }
    }
    return true;
}

i32 Edit::merge(const Path& path, const std::vector<Tag>& values) {
    // "CompoundTag combinedSources = new CompoundTag()": each laid over those before it
    for (const Tag v : values) {
        if (too_deep(v, 0)) return fail(Fault::kTooDeep);
        if (v.type != kCompound) {
            words_ = said_of(v);
            return fail(Fault::kExpectedObject);
        }
    }
    base::ByteBuf bytes;
    Doc doc;
    Tag combined;
    if (values.size() == 1) {
        combined = values[0];
    } else {
        Tree all = Tree::empty(kCompound);
        Edit of_them;
        of_them.begin(all, 1, most_);
        bool changed = false;
        for (const Tag v : values)
            if (!of_them.lay_over(all, v, changed)) return fail(Fault::kTooLarge);
        Writer(bytes).root(kCompound);
        all.write(bytes);
        if (doc.parse({bytes.data, bytes.len}, Form::kNameless, kTrusted) != Error::kNone) return fail(Fault::kTooDeep);
        combined = doc.root();
    }
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    // (Vanilla has a tag that nests deeper than it could read again. Not so here.)
    if (too_deep(combined, static_cast<u32>(path.nodes.size()) - (path.nodes[0].kind == PathNode::kMatchRoot)))
        return fail(Fault::kTooDeep);
    std::vector<Spot> in, targets;
    if (!parents(path, in)) return done(0);
    for (const Spot& parent : in)
        if (!step(path.nodes.back(), parent, kCompound, targets)) return done(0);
    i32 merged = 0;
    for (const Spot& target : targets) {
        if (target.tag->type() != kCompound) return about(Fault::kExpectedObject, *target.tag);
        // ("changed += originalTag.equals(targetObject) ? 0 : 1": it is another where one of its entries is.)
        bool changed = false;
        if (!lay_over(*target.tag, combined, changed)) return done(0);
        merged += changed;
    }
    return merged;
}

i32 Edit::remove_in(const PathNode& node, const Spot& parent) {
    Tree& tag = *parent.tag;
    const Type type = tag.type();
    // What stands there goes, and is let go of with the Edit.
    const auto lose = [&](u32 at) {
        Tree::Items& all = tag.own_items();
        weighs_ -= Tree::kWrap + all.at[at].weight();
        all.take(at, 1, &gone_);
        touched_ = true;
    };
    switch (node.kind) {
        case PathNode::kChild:
        case PathNode::kMatchObject: {
            if (type != kCompound) return 0;
            Tree::Fields& all = tag.own_fields();
            const u32 at = all.find(node.name);
            if (at == Tree::Fields::kNone) return 0;
            if (node.kind == PathNode::kMatchObject && !matches(Pattern(node).tag, all.at[at].value, true)) return 0;
            weighs_ -= Tree::of_name(node.name) + all.at[at].value.weight();
            gone_.push_back(all.take(at));
            touched_ = true;
            return 1;
        }
        case PathNode::kMatchRoot: return 0;
        case PathNode::kIndex: {
            if (!tag.collection()) return 0;
            const i64 at = element_at(node.index, tag.size());
            if (at < 0) return 0;
            if (type != kList) return put_numbers(parent, static_cast<u32>(at), 1, {});
            lose(static_cast<u32>(at));
            return 1;
        }
        case PathNode::kAll: {
            if (!tag.collection()) return 0;
            const u32 size = tag.size();
            if (size == 0) return 0;
            if (type != kList) return put_numbers(parent, 0, size, {}), static_cast<i32>(size);
            weighs_ -= tag.weight() - 5;
            gone_.push_back(std::move(tag));
            tag = Tree::empty(kList);
            touched_ = true;
            return static_cast<i32>(size);
        }
        case PathNode::kMatchElement: {
            if (type != kList || !tag.items()) return 0;
            const Pattern pattern(node);
            Tree::Items& all = tag.own_items();
            // (Those that stay close up once, however many go.)
            u32 stay = 0;
            for (u32 i = 0; i < all.size; ++i) {
                if (matches(pattern.tag, all.at[i], true)) {
                    weighs_ -= Tree::kWrap + all.at[i].weight();
                    gone_.push_back(std::move(all.at[i]));
                } else {
                    if (stay != i) all.at[stay] = std::move(all.at[i]);
                    ++stay;
                }
            }
            const u32 n = all.size - stay;
            all.size = stay;
            touched_ |= n != 0;
            return static_cast<i32>(n);
        }
    }
    return 0;
}

i32 Edit::remove(const Path& path) {
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Spot> in{{root_, nullptr, kEnd, 0}}, next;
    for (usize i = 0; i + 1 < path.nodes.size(); ++i) {
        const Pattern pattern(path.nodes[i]);
        next.clear();
        for (const Spot& s : in) look(path.nodes[i], pattern.tag, s, loose_, next);
        in.swap(next);
    }
    i32 n = 0;
    for (const Spot& parent : in) n += remove_in(path.nodes.back(), parent);
    return n;
}

}  // namespace nbt
