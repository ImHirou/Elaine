// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/edit.hpp"

#include <algorithm>

#include "nbt/snbt.hpp"

namespace nbt {

namespace {

using PathNode = Path::Node;

// IndexedElementNode: "actualIndex = index < 0 ? size + index : index"; -1 for one that is not in it.
i64 element_at(i32 index, u32 size) {
    const i64 at = index < 0 ? i64{size} + index : i64{index};
    return at >= 0 && at < i64{size} ? at : -1;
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

i32 Edit::fail(Fault why, std::string words, i32 index) {
    fault_ = why;
    words_ = std::move(words);
    index_ = index;
    return 0;
}

bool Edit::grow(usize bytes) {
    added_ += bytes;
    ++nodes_;
    if (LIKELY(added_ <= kMostAdded && nodes_ <= kMostNodes)) return true;
    fail(Fault::kTooLarge);
    return false;
}

Tag Edit::keep(Made& made) {
    const Error e = made.doc.parse({made.bytes.data, made.bytes.len}, Form::kNameless, kTrusted);
    if (e != Error::kNone) return fail(e == Error::kTooDeep ? Fault::kTooDeep : Fault::kTooLarge), Tag{};
    return made.doc.root();
}

// new CompoundTag(), new ListTag()
Tag Edit::empty(Type type) {
    static constexpr u8 kNoEntries[] = {kCompound, kEnd};
    static constexpr u8 kNoElements[] = {kList, kEnd, 0, 0, 0, 0};
    Made& made = made_.emplace_back();
    if (type == kCompound)
        made.bytes.append(kNoEntries, sizeof kNoEntries);
    else
        made.bytes.append(kNoElements, sizeof kNoElements);
    return keep(made);
}

Tag Edit::pattern_of(const PathNode& node) {
    if (node.pattern.empty()) return {};
    Made& made = made_.emplace_back();
    made.bytes.append(node.pattern.data(), node.pattern.size());
    return keep(made);
}

// Its entries - of a name that comes twice the last value in the place of the first (HashMap.put) - or its elements, as nodes.
bool Edit::open(Node& n) {
    if (n.open) return true;
    if (n.tag.type != kCompound && n.tag.type != kList) return true;
    if (nodes_ + n.tag.size() > kMostNodes) return fail(Fault::kTooLarge), false;
    nodes_ += n.tag.size();
    n.in.reserve(n.tag.size() + 1);
    if (n.tag.type == kCompound) {
        const ByName names(n.tag);
        for (const Tag e : n.tag.entries())
            if (names.first(e.name()).at == e.at) n.in.push_back({e.name(), names.get(e.name())});
    } else {
        for (const Tag e : n.tag.elements()) n.in.push_back({{}, e});
    }
    n.open = true;
    return true;
}

Edit::Node* Edit::child(Node& compound, std::string_view name) {
    for (Node& n : compound.in)
        if (n.name == name) return &n;
    return nullptr;
}

// CompoundTag.put of a name that is not there, ListTag.add.
bool Edit::add(Node& parent, std::string_view name, Tag value) {
    if (!grow(name.size() + value.bytes().size())) return false;
    parent.in.push_back({name, value});
    return touched_ = true;
}

// The numbers of an array.
bool Edit::numbers_of(const Node& array, std::vector<Tag>& out) {
    out.clear();
    if (array.tag.size() > kMostNodes) return fail(Fault::kTooLarge), false;
    out.reserve(array.tag.size() + 1);
    for (const Tag e : array.tag.elements()) out.push_back(e);
    return true;
}

// The array, of these numbers: each made what its elements are (NumericTag.byteValue, intValue, longValue).
bool Edit::put_numbers(Node& array, const std::vector<Tag>& numbers) {
    const Type type = array.tag.type;
    Made& made = made_.emplace_back();
    Writer w(made.bytes);
    w.root(type);
    w.put_int(static_cast<i32>(numbers.size()));
    for (const Tag n : numbers) {
        if (type == kByteArray)
            w.put_byte(n.byte_value());
        else if (type == kIntArray)
            w.put_int(n.int_value());
        else
            w.put_long(n.long_value());
    }
    const Tag now = keep(made);
    if (!now) return false;
    array.tag = now;
    return touched_ = true;
}

bool Edit::step(const PathNode& node, Node& parent, Tag make, std::vector<Node*>& out) {
    const Type type = parent.tag.type;
    switch (node.kind) {
        case PathNode::kChild: {
            if (type != kCompound) return true;
            if (!open(parent)) return false;
            if (Node* const n = child(parent, node.name)) {
                out.push_back(n);
            } else if (make) {
                if (!add(parent, node.name, make)) return false;
                out.push_back(&parent.in.back());
            }
            return true;
        }
        case PathNode::kMatchObject: {
            if (type != kCompound) return true;
            if (!open(parent)) return false;
            const Tag pattern = pattern_of(node);
            Node* const n = child(parent, node.name);
            if (!n) {
                if (!make) return true;
                if (!add(parent, node.name, pattern)) return false;
                out.push_back(&parent.in.back());
            } else if (matches(pattern, n->tag, true)) {
                out.push_back(n);
            }
            return true;
        }
        case PathNode::kMatchRoot:
            if (type == kCompound && matches(pattern_of(node), parent.tag, true)) out.push_back(&parent);
            return true;
        case PathNode::kIndex: {
            if (!parent.tag.collection()) return true;
            const i64 at = element_at(node.index, parent.tag.size());
            if (at < 0) return true;
            if (type == kList) {
                if (!open(parent)) return false;
                out.push_back(&parent.in[static_cast<usize>(at)]);
                return true;
            }
            i64 i = 0;
            for (const Tag e : parent.tag.elements())
                if (i++ == at) out.push_back(&loose_.emplace_back(Node{{}, e}));
            return true;
        }
        case PathNode::kAll: {
            if (!parent.tag.collection()) return true;
            if (type != kList) {
                // (An array that is empty takes what is made for none: it is a compound or a list, and addTag says no.)
                for (const Tag e : parent.tag.elements()) {
                    if (!grow(0)) return false;
                    out.push_back(&loose_.emplace_back(Node{{}, e}));
                }
                return true;
            }
            if (!open(parent)) return false;
            if (parent.in.empty() && make && !add(parent, {}, make)) return false;
            for (Node& n : parent.in) out.push_back(&n);
            return true;
        }
        case PathNode::kMatchElement: {
            if (type != kList) return true;
            if (!open(parent)) return false;
            const Tag pattern = pattern_of(node);
            const usize before = out.size();
            for (Node& n : parent.in)
                if (matches(pattern, n.tag, true)) out.push_back(&n);
            if (out.size() != before || !make) return true;
            if (!add(parent, {}, pattern)) return false;
            out.push_back(&parent.in.back());
            return true;
        }
    }
    return true;
}

// Each node but the last, with what the one behind it stands in made where there is nothing (createPreferredParentTag).
bool Edit::parents(const Path& path, std::vector<Node*>& out) {
    out.assign(1, &root_);
    std::vector<Node*> next;
    for (usize i = 0; i + 1 < path.nodes.size(); ++i) {
        const PathNode& behind = path.nodes[i + 1];
        const bool in_list =
            behind.kind == PathNode::kIndex || behind.kind == PathNode::kAll || behind.kind == PathNode::kMatchElement;
        const Tag make = empty(in_list ? kList : kCompound);
        next.clear();
        for (Node* const n : out)
            if (!step(path.nodes[i], *n, make, next)) return false;
        if (next.empty()) return fail(Fault::kNothingFound, path.text.substr(0, path.nodes[i].end)), false;
        out.swap(next);
    }
    return true;
}

i32 Edit::set_in(const PathNode& node, Node& parent, Tag value) {
    const Type type = parent.tag.type;
    // An entry or an element that is there becomes the value. (What it was before is a view: nothing of it was opened.)
    const auto replace = [&](Node& n) {
        if (!grow(value.bytes().size())) return 0;
        n.tag = value;
        touched_ = true;
        return 1;
    };
    switch (node.kind) {
        case PathNode::kChild: {
            if (type != kCompound || !open(parent)) return 0;
            Node* const n = child(parent, node.name);
            if (!n) return add(parent, node.name, value) ? 1 : 0;
            return equal(value, n->tag) ? 0 : replace(*n);
        }
        case PathNode::kMatchObject: {
            if (type != kCompound || !open(parent)) return 0;
            Node* const n = child(parent, node.name);
            if (!n || !matches(pattern_of(node), n->tag, true) || equal(value, n->tag)) return 0;
            return replace(*n);
        }
        case PathNode::kMatchRoot: return 0;
        case PathNode::kIndex: {
            if (!parent.tag.collection()) return 0;
            const i64 at = element_at(node.index, parent.tag.size());
            if (at < 0) return 0;
            if (type == kList) {
                if (!open(parent)) return 0;
                Node& n = parent.in[static_cast<usize>(at)];
                return equal(value, n.tag) ? 0 : replace(n);
            }
            std::vector<Tag> numbers;
            if (!numbers_of(parent, numbers)) return 0;
            // (A byte of 1 is no int of 1 (Tag.equals): the array takes it, and is as it was, and one was changed.)
            if (equal(value, numbers[static_cast<usize>(at)]) || !value.numeric()) return 0;
            numbers[static_cast<usize>(at)] = value;
            return put_numbers(parent, numbers) ? 1 : 0;
        }
        case PathNode::kAll: {
            if (!parent.tag.collection()) return 0;
            const u32 size = parent.tag.size();
            if (size == 0) {  // "list.addTag(0, toAdd.get()); return 1;" - whether or not it took it
                if (type == kList) return open(parent) && add(parent, {}, value) ? 1 : 0;
                if (value.numeric() && !put_numbers(parent, {value})) return 0;
                return 1;
            }
            u32 same = 0;
            for (const Tag e : parent.tag.elements()) same += equal(value, e);
            const i32 changed = static_cast<i32>(size - same);
            if (changed == 0) return 0;
            // "list.clear(); if (!list.addTag(0, newValue)) return 0;": an array that takes no such thing is empty now.
            if (type != kList) {
                if (size > kMostNodes) return fail(Fault::kTooLarge);
                return put_numbers(parent, std::vector<Tag>(value.numeric() ? size : 0, value)) && value.numeric() ? changed : 0;
            }
            if (!grow(usize{size} * (value.bytes().size() + 1)) || !open(parent)) return 0;
            for (Node& n : parent.in) n.tag = value;
            touched_ = true;
            return changed;
        }
        case PathNode::kMatchElement: {
            if (type != kList || !open(parent)) return 0;
            if (parent.in.empty()) return add(parent, {}, value) ? 1 : 0;
            const Tag pattern = pattern_of(node);
            i32 changed = 0;
            for (Node& n : parent.in) {
                if (!matches(pattern, n.tag, true) || equal(value, n.tag)) continue;
                if (!replace(n)) return 0;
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
    std::vector<Node*> in;
    if (!parents(path, in)) return 0;
    i32 n = 0;
    for (Node* const parent : in) {
        n = static_cast<i32>(static_cast<u32>(n) + static_cast<u32>(set_in(path.nodes.back(), *parent, value)));
        if (fault_ != Fault::kNone) return 0;
    }
    return n;
}

i32 Edit::insert(const Path& path, i32 index, const std::vector<Tag>& values) {
    for (const Tag v : values)
        if (too_deep(v, static_cast<u32>(path.nodes.size()))) return fail(Fault::kTooDeep);
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Node*> in, targets;
    if (!parents(path, in)) return 0;
    const Tag make = empty(kList);  // getOrCreate(target, ListTag::new)
    for (Node* const parent : in)
        if (!step(path.nodes.back(), *parent, make, targets)) return 0;
    i32 modified = 0;
    for (Node* const target : targets) {
        const Type type = target->tag.type;
        if (!target->tag.collection()) return fail(Fault::kExpectedList, said_of(target->tag));
        const i64 size = target->tag.size();
        // "index < 0 ? targetList.size() + index + 1 : index", and one more for each that went in
        const i64 at = index < 0 ? size + index + 1 : i64{index};
        const bool within = at >= 0 && at <= size;
        std::vector<Tag> fresh;
        for (const Tag v : values) {
            if (type != kList && !v.numeric()) continue;  // (addTag: false)
            if (!within) return fail(Fault::kInvalidIndex, {}, static_cast<i32>(at));
            if (!grow(v.bytes().size())) return 0;
            fresh.push_back(v);
        }
        if (fresh.empty()) continue;
        if (type == kList) {
            if (!open(*target)) return 0;
            std::vector<Node> nodes;
            nodes.reserve(fresh.size());
            for (const Tag v : fresh) nodes.push_back({{}, v});
            target->in.insert(target->in.begin() + at, std::make_move_iterator(nodes.begin()),
                              std::make_move_iterator(nodes.end()));
            touched_ = true;
        } else {
            std::vector<Tag> numbers;
            if (!numbers_of(*target, numbers)) return 0;
            numbers.insert(numbers.begin() + at, fresh.begin(), fresh.end());
            if (!put_numbers(*target, numbers)) return 0;
        }
        ++modified;
    }
    return modified;
}

i32 Edit::merge(const Path& path, const std::vector<Tag>& values) {
    // "CompoundTag combinedSources = new CompoundTag()": each laid over those before it
    Tag combined = empty(kCompound);
    for (const Tag v : values) {
        if (too_deep(v, 0)) return fail(Fault::kTooDeep);
        if (v.type != kCompound) return fail(Fault::kExpectedObject, said_of(v));
        if (values.size() == 1) {
            combined = v;
            break;
        }
        if (!grow(v.bytes().size())) return 0;
        Made& made = made_.emplace_back();
        Writer(made.bytes).root(kCompound);
        nbt::merge(combined, v, made.bytes);
        if (combined = keep(made); !combined) return 0;
    }
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Node*> in, targets;
    if (!parents(path, in)) return 0;
    const Tag make = empty(kCompound);
    for (Node* const parent : in)
        if (!step(path.nodes.back(), *parent, make, targets)) return 0;
    i32 changed = 0;
    for (Node* const target : targets) {
        if (target->tag.type != kCompound) return fail(Fault::kExpectedObject, said_of(target->tag));
        if (!grow(combined.bytes().size())) return 0;
        Made& made = made_.emplace_back();
        Writer(made.bytes).root(kCompound);
        nbt::merge(target->tag, combined, made.bytes);
        const Tag now = keep(made);
        if (!now) return 0;
        if (equal(target->tag, now)) continue;
        target->tag = now;
        touched_ = true;
        ++changed;
    }
    return changed;
}

i32 Edit::remove_in(const PathNode& node, Node& parent) {
    const Type type = parent.tag.type;
    switch (node.kind) {
        case PathNode::kChild:
        case PathNode::kMatchObject: {
            if (type != kCompound || !open(parent)) return 0;
            Node* const n = child(parent, node.name);
            if (!n || (node.kind == PathNode::kMatchObject && !matches(pattern_of(node), n->tag, true))) return 0;
            parent.in.erase(parent.in.begin() + (n - parent.in.data()));
            touched_ = true;
            return 1;
        }
        case PathNode::kMatchRoot: return 0;
        case PathNode::kIndex: {
            if (!parent.tag.collection()) return 0;
            const i64 at = element_at(node.index, parent.tag.size());
            if (at < 0) return 0;
            if (type == kList) {
                if (!open(parent)) return 0;
                parent.in.erase(parent.in.begin() + at);
                touched_ = true;
                return 1;
            }
            std::vector<Tag> numbers;
            if (!numbers_of(parent, numbers)) return 0;
            numbers.erase(numbers.begin() + at);
            return put_numbers(parent, numbers) ? 1 : 0;
        }
        case PathNode::kAll: {
            if (!parent.tag.collection()) return 0;
            const u32 size = parent.tag.size();
            if (size == 0) return 0;
            if (type != kList) return put_numbers(parent, {}) ? static_cast<i32>(size) : 0;
            parent.open = true;  // (nothing of it is looked at any more)
            parent.in.clear();
            touched_ = true;
            return static_cast<i32>(size);
        }
        case PathNode::kMatchElement: {
            if (type != kList || !open(parent)) return 0;
            const Tag pattern = pattern_of(node);
            const usize n = std::erase_if(parent.in, [&](const Node& e) { return matches(pattern, e.tag, true); });
            touched_ |= n != 0;
            return static_cast<i32>(n);
        }
    }
    return 0;
}

i32 Edit::remove(const Path& path) {
    if (path.nodes.empty()) return fail(Fault::kNoPath);
    std::vector<Node*> in{&root_}, next;
    for (usize i = 0; i + 1 < path.nodes.size(); ++i) {
        next.clear();
        for (Node* const n : in)
            if (!step(path.nodes[i], *n, {}, next)) return 0;
        in.swap(next);
    }
    i32 n = 0;
    for (Node* const parent : in) {
        n += remove_in(path.nodes.back(), *parent);
        if (fault_ != Fault::kNone) return 0;
    }
    return n;
}

void Edit::write(const Node& n, base::ByteBuf& out) {
    Writer w(out);
    if (!n.open) return w.put_raw(n.tag.bytes());
    if (n.tag.type == kCompound) {
        for (const Node& e : n.in) {
            w.entry(e.tag.type, e.name);
            write(e, out);
        }
        return w.end_compound();
    }
    // ListTag.write: one type, or compounds - and in those what is none, and what would be taken for a wrapper, wrapped
    Type of = kEnd;
    for (const Node& e : n.in) {
        if (of != kEnd && of != e.tag.type) {
            of = kCompound;
            break;
        }
        of = e.tag.type;
    }
    const auto wrapper = [](const Node& e) {
        return e.open ? !e.in.empty() && std::all_of(e.in.begin(), e.in.end(), [](const Node& k) { return k.name.empty(); })
                      : e.tag.wrapper();
    };
    w.begin_list(of, static_cast<u32>(n.in.size()));
    for (const Node& e : n.in) {
        const bool wrap = of == kCompound && (e.tag.type != kCompound || wrapper(e));
        if (wrap) w.entry(e.tag.type, {});
        write(e, out);
        if (wrap) w.end_compound();
    }
}

void Edit::write(base::ByteBuf& out) const {
    Writer(out).root(root_.tag.type);
    write(root_, out);
}

}  // namespace nbt
