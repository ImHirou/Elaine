// SPDX-License-Identifier: GPL-3.0-or-later
#include "text/text.hpp"

#include "base/java_number.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>

#include "base/log.hpp"
#include "nbt/nbt.hpp"
#include "proto/gen/current.hpp"
#include "text/component.hpp"

#include PROTO_GEN_LANG_HPP

namespace text {

namespace {

// TextColor.NAMED_COLORS, in the order of Color.
constexpr std::string_view kColorNames[] = {"black", "dark_blue",    "dark_green", "dark_aqua", "dark_red", "dark_purple",
                                            "gold",  "gray",         "dark_gray",  "blue",      "green",    "aqua",
                                            "red",   "light_purple", "yellow",     "white"};

}  // namespace

// A Text as an NBT compound with its fields in no particular order and every list a list of
// compounds - a spelling ComponentSerialization.CODEC reads, which transcode() then writes out
// as vanilla would.
struct Loose {
    nbt::Writer w;
};

void Text::write(Loose& l) const {
    nbt::Writer& w = l.w;
    nbt::Doc doc;  // (of a tag that is a component already)
    nbt::Tag own;  // ...what is appended to it: siblings, ahead of those that are appended here (MutableComponent.append)
    if (translate_) {
        w.put_string("translate", text_);
        if (!args_.empty()) {
            w.begin_list("with", nbt::kCompound, static_cast<u32>(args_.size()));
            for (const Arg& a : args_) {
                switch (a.kind) {  // a number or a string as {"": x}: how a mixed list carries it
                    case Arg::kString:
                        w.put_string("", a.s);
                        w.end_compound();
                        break;
                    case Arg::kInt:
                        w.put_int("", static_cast<i32>(a.n));
                        w.end_compound();
                        break;
                    case Arg::kLong:
                        w.put_long("", a.n);
                        w.end_compound();
                        break;
                    case Arg::kFloat:
                        w.put_float("", static_cast<float>(a.d));
                        w.end_compound();
                        break;
                    case Arg::kDouble:
                        w.put_double("", a.d);
                        w.end_compound();
                        break;
                    case Arg::kText: a.text[0].write(l); break;
                }
            }
        }
    } else if (!raw_.empty()) {
        // A tag that is a component already: its entries - or, of plain text, the text.
        if (doc.parse(raw_, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && doc.root().type == nbt::kCompound) {
            if (!extra_.empty()) own = doc.root().get("extra");
            for (const nbt::Tag e : doc.root().entries())
                if (!own || e.name() != "extra") w.put_raw(e.name(), e.type, e.bytes());
        } else if (doc.root().type == nbt::kString) {
            w.put_string_raw("text", doc.root().str());
        } else {
            w.put_string("text", "");
        }
    } else {
        w.put_string("text", text_);
    }
    if (!extra_.empty()) {
        w.begin_list("extra", nbt::kCompound, static_cast<u32>(extra_.size() + (own.collection() ? own.size() : 0)));
        if (own.collection())
            for (const nbt::Tag e : own.elements()) {
                if (e.type == nbt::kCompound)
                    for (const nbt::Tag f : e.entries()) w.put_raw(f.name(), f.type, f.bytes());
                else
                    w.put_string_raw("text", e.type == nbt::kString ? e.str() : std::string_view());
                w.end_compound();
            }
        for (const Text& child : extra_) child.write(l);
    }
    if (!style_.empty()) {
        nbt::Doc said;
        if (said.parse(style_, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && said.root().type == nbt::kCompound)
            for (const nbt::Tag e : said.root().entries()) w.put_raw(e.name(), e.type, e.bytes());
    }
    if (rgb_ >= 0) {
        char hex[8];
        std::snprintf(hex, sizeof hex, "#%06X", static_cast<unsigned>(rgb_));
        w.put_string("color", hex);
    } else if (color_ != Color::kNone) {
        w.put_string("color", kColorNames[static_cast<u32>(color_)]);
    }
    if (bold_) w.put_byte("bold", 1);
    if (italic_) w.put_byte("italic", 1);
    if (underlined_) w.put_byte("underlined", 1);
    if (has_click_) {
        w.begin_compound("click_event");
        w.put_string("action", click_copies_  ? "copy_to_clipboard"
                               : click_opens_ ? "open_url"
                               : click_runs_  ? "run_command"
                                              : "suggest_command");
        w.put_string(click_copies_ ? "value" : click_opens_ ? "url" : "command", click_);
        w.end_compound();
    }
    if (has_insertion_) w.put_string("insertion", insertion_);
    if (hover_ == Hover::kEntity) {
        w.begin_compound("hover_event");
        w.put_string("action", "show_entity");
        w.put_string("id", hover_id_);
        const i32 parts[4] = {static_cast<i32>(hover_uuid_.hi >> 32), static_cast<i32>(hover_uuid_.hi),
                              static_cast<i32>(hover_uuid_.lo >> 32), static_cast<i32>(hover_uuid_.lo)};
        w.put_int_array("uuid", parts);
        w.begin_compound("name");
        hover_text_[0].write(l);
        w.end_compound();
    } else if (hover_ == Hover::kText) {
        w.begin_compound("hover_event");
        w.put_string("action", "show_text");
        w.begin_compound("value");
        hover_text_[0].write(l);
        w.end_compound();
    } else if (hover_ == Hover::kItem) {
        w.begin_compound("hover_event");
        w.put_string("action", "show_item");
        w.put_string("id", hover_id_);
        w.put_int("count", static_cast<i32>(hover_count_));
        if (hover_components_.size() > 1) w.put_raw("components", nbt::kCompound, std::span(hover_components_).subspan(1));
        w.end_compound();
    }
    w.end_compound();
}

void Text::encode(base::ByteBuf& out) const {
    thread_local base::ByteBuf raw;
    thread_local nbt::Doc doc;
    raw.clear();
    Loose l{nbt::Writer(raw)};
    l.w.root(nbt::kCompound);
    write(l);
    const u32 before = out.len;
    if (doc.parse({raw.data, raw.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
        transcode(doc.root(), out) == Result::kOk)
        return;
    // Something no component of vanilla's can hold (a control character in a command to
    // suggest): the words alone.
    LOG_WARN("a text component could not be encoded: %s", plain().c_str());
    out.len = before;
    nbt::Writer w(out);
    w.root(nbt::kString);
    w.put_string(plain());
}

// TranslatableContents.decompose: "%s" and "%1$s" take arguments, "%%" is a percent sign, and
// anything else makes the whole format its own text.
namespace {

// Component.getString of a component that is a tag: the text, a translation's English with its
// arguments, and the children.
void plain_of(nbt::Tag t, std::string& out) {
    if (t.type == nbt::kString) {
        out += t.str();
        return;
    }
    if (t.type != nbt::kCompound) return;
    if (const nbt::Tag text = t.get("text"); text.type == nbt::kString) out += text.str();
    if (const nbt::Tag key = t.get("translate"); key.type == nbt::kString) {
        // TranslatableContents.decompose: "%s" and "%n$s" are the arguments, "%%" a percent sign; a format that is
        // anything else is said as it stands.
        const std::string_view fmt = lang(key.str());
        std::vector<nbt::Tag> args;
        if (const nbt::Tag with = t.get("with"); with.collection())
            for (const nbt::Tag arg : with.elements()) args.push_back(arg);
        std::string made;
        bool ok = true;
        u32 next = 0;
        for (usize i = 0; i < fmt.size() && ok;) {
            if (fmt[i] != '%') {
                made += fmt[i++];
                continue;
            }
            usize j = i + 1;
            u32 index = 0;
            bool explicit_index = false;
            while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') index = index * 10 + static_cast<u32>(fmt[j++] - '0');
            if (j > i + 1 && j < fmt.size() && fmt[j] == '$') {
                explicit_index = true;
                ++j;
            } else {
                j = i + 1;
            }
            const char kind = j < fmt.size() ? fmt[j] : '\0';
            if (kind == '%' && !explicit_index) {
                made += '%';
            } else if (kind == 's') {
                const u32 at = explicit_index ? index - 1 : next++;
                if (at >= args.size()) {
                    ok = false;
                    break;
                }
                const nbt::Tag arg = args[at];
                if (arg.type == nbt::kFloat)
                    made += java_float(static_cast<float>(arg.as_double()));
                else if (arg.type == nbt::kDouble)
                    made += java_double(arg.as_double());
                else if (arg.numeric())
                    made += std::to_string(arg.as_long());
                else
                    plain_of(arg, made);
            } else {
                ok = false;
            }
            i = j + 1;
        }
        out += ok ? std::string_view(made) : fmt;
    }
    // ObjectContents.visit: what it says is to stand in its place, or its defaultFallback - of a player's head "[<name> head]",
    // of a sprite "[<sprite>]" or "[<sprite>@<atlas>]".
    if (const nbt::Tag player = t.get("player"), sprite = t.get("sprite"); player || sprite) {
        if (const nbt::Tag instead = t.get("fallback")) {
            plain_of(instead, out);
        } else if (sprite) {
            const auto short_name = [](std::string_view id) {
                static constexpr std::string_view kVanilla = "minecraft:";
                return id.starts_with(kVanilla) ? id.substr(kVanilla.size()) : id;
            };
            out += '[';
            out += short_name(sprite.str());
            if (const nbt::Tag atlas = t.get("atlas")) out += '@', out += short_name(atlas.str());
            out += ']';
        } else if (const nbt::Tag name = player.get("name"); name.type == nbt::kString) {
            out += '[';
            out += name.str();
            out += " head]";
        } else {
            out += "[unknown player head]";
        }
    }
    if (const nbt::Tag extra = t.get("extra"); extra.type == nbt::kList)
        for (const nbt::Tag child : extra.elements()) plain_of(child, out);
}

}  // namespace

void Text::plain(std::string& out) const {
    if (!raw_.empty()) {
        nbt::Doc doc;
        if (doc.parse(raw_, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) plain_of(doc.root(), out);
    } else if (!translate_) {
        out += text_;
    } else {
        const std::string_view fmt = lang(text_);
        std::string made;
        bool ok = true;
        u32 next = 0;
        for (usize i = 0; i < fmt.size() && ok;) {
            if (fmt[i] != '%') {
                made += fmt[i++];
                continue;
            }
            usize j = i + 1;
            u32 index = 0;
            bool explicit_index = false;
            while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') index = index * 10 + static_cast<u32>(fmt[j++] - '0');
            if (j > i + 1 && j < fmt.size() && fmt[j] == '$') {
                explicit_index = true;
                ++j;
            } else {
                j = i + 1;
            }
            const char kind = j < fmt.size() ? fmt[j] : '\0';
            if (kind == '%' && !explicit_index) {
                made += '%';
            } else if (kind == 's') {
                const u32 at = explicit_index ? index - 1 : next++;
                if (at >= args_.size()) {
                    ok = false;
                    break;
                }
                const Arg& a = args_[at];
                if (a.kind == Arg::kString) {
                    made += a.s;
                } else if (a.kind == Arg::kText) {
                    a.text[0].plain(made);
                } else if (a.kind == Arg::kFloat) {
                    made += java_float(static_cast<float>(a.d));
                } else if (a.kind == Arg::kDouble) {
                    made += java_double(a.d);
                } else {
                    made += std::to_string(a.n);
                }
            } else {
                ok = false;
            }
            i = j + 1;
        }
        out += ok ? std::string_view(made) : fmt;
    }
    for (const Text& child : extra_) child.plain(out);
}

std::string Text::plain() const {
    std::string out;
    plain(out);
    return out;
}

std::string_view lang(std::string_view key) {
    using proto::gen::lang::kEntries;
    usize lo = 0, hi = std::size(kEntries);
    while (lo < hi) {
        const usize mid = (lo + hi) / 2;
        if (kEntries[mid].key < key) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < std::size(kEntries) && kEntries[lo].key == key ? kEntries[lo].text : key;
}

std::string java_format_double(double v) { return base::java_format_fixed(v, 6); }
std::string java_float(float v) { return base::java_float(v); }
std::string java_double(double v) { return base::java_double(v); }

std::string_view uuid_letters(Uuid u, char (&out)[36]) {
    static constexpr char kHex[] = "0123456789abcdef";
    char* p = out;
    for (u32 i = 0; i < 32; ++i) {
        if (i == 8 || i == 12 || i == 16 || i == 20) *p++ = '-';
        const u64 half = i < 16 ? u.hi : u.lo;
        *p++ = kHex[(half >> (60 - 4 * (i & 15))) & 15];
    }
    return {out, 36};
}
std::string uuid_string(Uuid u) {
    char out[36];
    return std::string(uuid_letters(u, out));
}

}  // namespace text
