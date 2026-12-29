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

// Component.getString ("super.getString(1048576)"): so many letters at most, a letter being a char of Java's, of so many pieces
// (FormattedText.visit: DEFAULT_MAX_ITERATION) - a sentence whose arguments are sentences, each of which says its own twice, is
// as long as two to the power of how deep they lie.
struct Spoken {
    static constexpr usize kLetters = 1'048'576;
    static constexpr u32 kPieces = 65'536;
    // Ours: a text of "" says nothing and is no piece, so that vanilla goes through as many of those as there are.
    static constexpr u32 kLookedAt = 4 * kPieces;

    std::string& out;
    usize letters = kLetters;
    u32 pieces = kPieces, looked_at = 0;

    // False: that was it.
    bool put(std::string_view s) {
        if (pieces == 0 || letters == 0) return false;
        --pieces;
        usize n = 0, end = 0;
        for (usize next = 0; next < s.size(); end = next) {
            const u8 lead = static_cast<u8>(s[next]);
            n += lead >= 0xF0 ? 2 : 1;  // (two surrogates)
            if (n > letters) break;
            while (++next < s.size() && (static_cast<u8>(s[next]) & 0xC0) == 0x80) {}
        }
        out += s.substr(0, end);
        letters -= std::min(n, letters);
        return true;
    }
};

namespace {

// TranslatableContents.decompose: "%s" and "%1$s" take arguments (`arg` says one: false, that was it), "%%" is a percent sign,
// and anything else makes the whole format its own text.
template <class F>
bool say_format(Spoken& said, std::string_view fmt, usize args, F&& arg) {
    for (const bool aloud : {false, true}) {
        usize next = 0;
        for (usize i = 0; i < fmt.size();) {
            const usize at = std::min(fmt.find('%', i), fmt.size());
            if (aloud && at > i && !said.put(fmt.substr(i, at - i))) return false;
            if (at == fmt.size()) break;
            usize j = at + 1, index = 0;
            while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9')
                index = std::min<usize>(index * 10 + static_cast<usize>(fmt[j++] - '0'), INT32_MAX);
            const bool explicit_index = j > at + 1 && j < fmt.size() && fmt[j] == '$';
            if (explicit_index)
                ++j;
            else
                j = at + 1;
            const char kind = j < fmt.size() ? fmt[j] : '\0';
            if (kind == '%' && !explicit_index) {
                if (aloud && !said.put("%")) return false;
            } else if (const usize which = kind != 's' ? args : explicit_index ? index - 1 : next++; which < args) {
                if (aloud && !arg(which)) return false;
            } else {
                return said.put(fmt);
            }
            i = j + 1;
        }
    }
    return true;
}

// Component.getString of a component that is a tag: the text, a translation's English with its
// arguments, and the children. False: that was it.
bool say_tag(nbt::Tag t, Spoken& said) {
    if (++said.looked_at > Spoken::kLookedAt) return false;
    if (t.type == nbt::kString) return t.str().empty() || said.put(t.str());
    if (t.type != nbt::kCompound) return true;
    // (PlainTextContents.create: of "" it is EMPTY, which says nothing.)
    if (const nbt::Tag text = t.get("text"); text.type == nbt::kString && !text.str().empty() && !said.put(text.str()))
        return false;
    if (const nbt::Tag key = t.get("translate"); key.type == nbt::kString) {
        const std::string_view name = key.str();
        std::string_view fmt = lang(name);
        // "language.getOrDefault(this.key, this.fallback)"
        if (const nbt::Tag instead = t.get("fallback"); fmt.data() == name.data() && instead.type == nbt::kString)
            fmt = instead.str();
        std::vector<nbt::Tag> args;
        if (const nbt::Tag with = t.get("with"); with.collection())
            for (const nbt::Tag arg : with.elements()) args.push_back(arg);
        const bool on = say_format(said, fmt, args.size(), [&](usize i) {
            const nbt::Tag arg = args[i];
            if (arg.type == nbt::kFloat) return said.put(java_float(static_cast<float>(arg.as_double())));
            if (arg.type == nbt::kDouble) return said.put(java_double(arg.as_double()));
            if (arg.numeric()) return said.put(std::to_string(arg.as_long()));
            return say_tag(arg, said);
        });
        if (!on) return false;
    }
    // KeybindContents: a server knows no keys, and says the name (KeybindResolver.keyResolver). SelectorContents: as it is
    // written.
    for (const std::string_view as_it_stands : {"keybind", "selector"})
        if (const nbt::Tag its = t.get(as_it_stands); its.type == nbt::kString && !its.str().empty() && !said.put(its.str()))
            return false;
    // ObjectContents.visit: what it says is to stand in its place, or its defaultFallback - of a player's head "[<name> head]",
    // of a sprite "[<sprite>]" or "[<sprite>@<atlas>]".
    if (const nbt::Tag player = t.get("player"), sprite = t.get("sprite"); player || sprite) {
        std::string made = "[unknown player head]";
        if (const nbt::Tag instead = t.get("fallback")) {
            if (!say_tag(instead, said)) return false;
            made.clear();
        } else if (sprite) {
            const auto short_name = [](std::string_view id) {
                static constexpr std::string_view kVanilla = "minecraft:";
                return id.starts_with(kVanilla) ? id.substr(kVanilla.size()) : id;
            };
            made = '[';
            made += short_name(sprite.str());
            if (const nbt::Tag atlas = t.get("atlas")) made += '@', made += short_name(atlas.str());
            made += ']';
        } else if (const nbt::Tag name = player.get("name"); name.type == nbt::kString) {
            made = '[';
            made += name.str();
            made += " head]";
        }
        if (!made.empty() && !said.put(made)) return false;
    }
    if (const nbt::Tag extra = t.get("extra"); extra.type == nbt::kList)
        for (const nbt::Tag child : extra.elements())
            if (!say_tag(child, said)) return false;
    return true;
}

}  // namespace

bool Text::say(Spoken& said) const {
    if (!raw_.empty()) {
        nbt::Doc doc;
        if (doc.parse(raw_, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && !say_tag(doc.root(), said)) return false;
    } else if (!translate_) {
        if (!text_.empty() && !said.put(text_)) return false;
    } else {
        const bool on = say_format(said, lang(text_), args_.size(), [&](usize i) {
            const Arg& a = args_[i];
            switch (a.kind) {
                case Arg::kString: return said.put(a.s);
                case Arg::kText: return a.text[0].say(said);
                case Arg::kFloat: return said.put(java_float(static_cast<float>(a.d)));
                case Arg::kDouble: return said.put(java_double(a.d));
                default: return said.put(std::to_string(a.n));
            }
        });
        if (!on) return false;
    }
    for (const Text& child : extra_)
        if (!child.say(said)) return false;
    return true;
}

void Text::plain(std::string& out) const {
    Spoken said{out};
    say(said);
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
