// SPDX-License-Identifier: GPL-3.0-or-later
// /data (net.minecraft.server.commands.data.DataCommands, 26.3): merge, get, modify and remove, of an entity, a block entity and
// a storage. What each of the three is, read and written, is server/commands/data_access.cpp; what is done to a tag along a path
// nbt/edit.hpp. docs/conventions/commands.md, "/data".
#include <algorithm>

#include "nbt/snbt.hpp"
#include "server/commands/data_access.hpp"
#include "server/items/loot_level.hpp"

namespace server {

using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// A list of these, as ListTag.write writes one: of one type, or - where they are of several - of compounds, in which what is
// none, and what would be taken for a wrapper, is wrapped.
void write_list(const std::vector<nbt::Tag>& tags, base::ByteBuf& out) {
    nbt::Writer w(out);
    nbt::Type of = tags.empty() ? nbt::kEnd : tags[0].type;
    for (const nbt::Tag t : tags)
        if (t.type != of) of = nbt::kCompound;
    w.root(nbt::kList);
    w.begin_list(of, static_cast<u32>(tags.size()));
    for (const nbt::Tag t : tags) {
        const bool wrap = of == nbt::kCompound && (t.type != nbt::kCompound || t.wrapper());
        if (wrap) w.entry(t.type, {});
        w.put_raw(t.bytes());
        if (wrap) w.end_compound();
    }
}

// String.substring of modified UTF-8: a unit of Java's is a sequence of its own there, a half of a pair too.
std::string_view units(std::string_view s, i32 from, i32 to) {
    const auto at = [&](i32 unit) {
        usize i = 0;
        for (; i < s.size() && unit > 0; --unit) {
            ++i;
            while (i < s.size() && (static_cast<u8>(s[i]) & 0xC0) == 0x80) ++i;
        }
        return i;
    };
    const usize begin = at(from), end = at(to);
    return s.substr(begin, end - begin);
}

}  // namespace

// What a modification is made with: views into the one of the others that has them.
struct Game::DataAccess::Sources {
    DataWhole brought;
    DataRead read;
    base::ByteBuf made;
    nbt::Doc doc;
    std::vector<nbt::Tag> tags;

    bool take_list(std::span<const u8> bytes) {
        tags.clear();
        constexpr nbt::Limits kDeeper{nbt::kTrusted.quota, nbt::kTrusted.depth + 2};  // (each is in a list, and maybe wrapped)
        if (doc.parse(bytes, nbt::Form::kNameless, kDeeper) != nbt::Error::kNone || doc.root().type != nbt::kList) return false;
        for (const nbt::Tag t : doc.root().elements()) tags.push_back(t);
        return true;
    }
};

// decorateModification: getSingletonSource, resolveSourcePath, stringifyTagList, a number that is computed,
// NbtTagArgument.getNbtTag.
bool Game::DataAccess::sources(cmd::Invocation& in, At at, Sources& out) {
    // (The game that read the line has found them for this one.)
    if (in.stacks) return out.take_list(*in.stacks) || in.fail(Text::literal("What was brought could not be read"));
    if (in.value("provider")) {
        if (!Tables::computed(in, out.made)) return false;
        if (out.doc.parse({out.made.data, out.made.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        out.tags.assign(1, out.doc.root());
        return true;
    }
    if (in.value("source") == nullptr) {
        const std::vector<u8>& value = in.value("value")->tag;
        if (out.doc.parse(value, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
            return in.fail(tr("arguments.nbtpath.too_deep"));
        out.tags.assign(1, out.doc.root());
        return true;
    }
    DataTarget source;
    if (!at(in, "source", source, out.brought)) return false;
    const cmd::Value* const value = in.value("sourcePath");
    const nbt::Path* const path = value ? &value->path : nullptr;
    Text why;
    if (out.brought.root)
        along(out.brought.root, path, Want::kTags, out.read);
    else if (!read(in.game, source, path, Want::kTags, out.read, why))
        return in.fail(why);
    if (out.read.count == 0) return in.fail(tr("arguments.nbtpath.nothing_found").arg(out.read.missing));
    // (What is found is all handed over, or it is an error: whoever takes the last of these takes one.)
    if (out.read.found.size() != out.read.count) return in.fail(Text::literal("What was found could not be read"));
    out.tags = std::move(out.read.found);
    if (!in.has("string")) return true;
    // stringifyTagList: "StringTag.valueOf(stringProcessor.process(getAsText(tag)))", of each
    nbt::Writer w(out.made);
    w.root(nbt::kList);
    w.begin_list(nbt::kString, static_cast<u32>(out.tags.size()));
    std::string number;
    for (const nbt::Tag tag : out.tags) {
        std::string_view text;
        if (tag.type == nbt::kString) {
            text = tag.str();
        } else if (tag.numeric()) {  // "primitiveTag.toString()"
            number.clear();
            nbt::print_snbt(tag, number);
            text = number;
        } else {
            return in.fail(tr("commands.data.modify.expected_value").arg(nbt::said_of(tag)));
        }
        if (in.value("start")) {
            // substring: "getOffset(index, length)": from the end if it is below nought; validatedSubstring
            const i32 length = static_cast<i32>(nbt::utf16_length(text));
            const auto offset = [&](std::string_view name) {
                const i32 index = in.integer(name);
                return index < 0 ? length + index : index;
            };
            const i32 start = offset("start"), end = in.value("end") ? offset("end") : length;
            if (start < 0 || end > length || start > end)
                return in.fail(tr("commands.data.modify.invalid_substring").arg(start).arg(end));
            text = units(text, start, end);
        }
        w.put_string_raw(text);
    }
    return out.take_list({out.made.data, out.made.len});
}

bool Game::DataAccess::sources(cmd::Invocation& in, At at, std::vector<u8>& out) {
    Sources found;
    if (!sources(in, at, found)) return false;
    base::ByteBuf list;
    write_list(found.tags, list);
    if (list.len > Storages::kMostOfOne)
        return in.fail(Text::literal("What it is to be changed with is too much to bring from one dimension to another"));
    out.assign(list.data, list.data + list.len);
    return true;
}

i32 Game::DataAccess::command(cmd::Invocation& in, At at) {
    Game& g = in.game;
    DataTarget target;
    DataWhole unused;
    Text why;
    const std::string_view what = in.steps[1].name;

    if (what == "get") {
        if (!at(in, "target", target, unused)) return 0;
        const cmd::Value* const path = in.value("path");
        const cmd::Value* const scale = in.value("scale");
        // (Nothing of it is copied, and no text is made, where nobody reads it: `execute store result ... run data get` is how a
        // pack counts what a list holds.)
        const bool shows = !scale && in.heard(false);
        DataRead data;
        if (!read(g, target, path ? &path->path : nullptr, shows ? Want::kShown : Want::kSize, data, why)) return in.fail(why);
        // getSingleTag
        if (data.count == 0) return in.fail(tr("arguments.nbtpath.nothing_found").arg(data.missing));
        if (data.count > 1) return in.fail(tr("commands.data.get.multiple"));
        const bool numeric = data.type >= nbt::kByte && data.type <= nbt::kDouble;
        if (scale) {  // getNumeric
            if (!numeric) return in.fail(tr("commands.data.get.invalid").arg(path->path.text));
            const i32 result = proto::floor_int(data.number * scale->number);
            if (in.heard(false)) in.success(scaled(g, target, path->path, scale->number, result), false);
            return result;
        }
        if (shows) in.success(printed(g, target, data), false);
        // getData: a number, floored; how many a list, an array or a compound holds; how long a string is. Of all of it: 1.
        return !path ? 1 : numeric ? proto::floor_int(data.number) : static_cast<i32>(data.size);
    }

    Sources source;
    if (what == "modify" && !sources(in, at, source)) return 0;
    if (!at(in, "target", target, unused)) return 0;
    const bool heard = in.heard(true);
    const Text said = heard && target.kind == DataTarget::kEntity ? modified(g, target) : Text();
    i32 count = 0;
    bool done;
    if (what == "merge") {
        // mergeData: "old.copy().merge(nbt)", of the whole tag: what `{}` leads to.
        if (source.doc.parse(in.value("nbt")->tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
            return in.fail(tr("arguments.nbtpath.too_deep"));
        source.tags.assign(1, source.doc.root());
        nbt::Path whole;
        whole.nodes.push_back({nbt::Path::Node::kMatchRoot, {}, 0, {nbt::kCompound, nbt::kEnd}, 0});
        done = change(g, target, [&](nbt::Edit& e) { return e.merge(whole, source.tags); }, count, why);
    } else if (what == "remove") {
        const nbt::Path& path = in.value("path")->path;
        done = change(g, target, [&](nbt::Edit& e) { return e.remove(path); }, count, why);
    } else {
        const nbt::Path& path = in.value("targetPath")->path;
        const std::string_view how = in.steps[5].name;
        done = change(
            g, target,
            [&](nbt::Edit& e) {
                if (how == "insert") return e.insert(path, in.integer("index"), source.tags);
                if (how == "prepend") return e.insert(path, 0, source.tags);
                if (how == "append") return e.insert(path, -1, source.tags);
                if (how == "merge") return e.merge(path, source.tags);
                return e.set(path, source.tags.back());  // "Iterables.getLast(source)"
            },
            count, why);
    }
    if (!done) return in.fail(why);
    // (What was changed so that it is no more - an item without a stack - is named as it was.)
    if (heard) {
        const bool gone = target.kind == DataTarget::kEntity && g.ents_.by_slot(target.slot) == kNone;
        in.success(gone ? said : modified(g, target));
    }
    return count;
}

}  // namespace server
