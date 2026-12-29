// SPDX-License-Identifier: GPL-3.0-or-later
#include "text/component.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/identifier.hpp"
#include "text/text.hpp"
#include "world/block.hpp"

namespace text {

namespace {

using nbt::Tag;

constexpr u32 kNone = ~0u;
// Components inside components - children, arguments, hover texts, lists of lists. Vanilla
// follows them as deep as NBT nests (512); what a client builds is a few deep.
constexpr u32 kMaxDepth = 32;

// The names a component's compound is asked for, in the order its codec writes them:
// the contents first (each type its own fields), then "extra", then Style.Serializer's fields.
enum Key : u32 {
    kType,
    kText,
    kTranslate,
    kFallback,
    kWith,
    kKeybind,
    kScore,
    kSelector,
    kNbt,
    kInterpret,
    kPlainKey,
    kSeparator,
    kSource,
    kEntity,
    kBlock,
    kStorage,
    kObject,
    kAtlas,
    kSprite,
    kPlayer,
    kHat,
    kExtra,
    kColor,
    kShadowColor,
    kBold,
    kItalic,
    kUnderlined,
    kStrikethrough,
    kObfuscated,
    kClickEvent,
    kHoverEvent,
    kInsertion,
    kFont,
    kKeyCount,
};
constexpr std::string_view kKeyName[kKeyCount] = {
    "type",          "text",       "translate",   "fallback",    "with",      "keybind",      "score",   "selector", "nbt",
    "interpret",     "plain",      "separator",   "source",      "entity",    "block",        "storage", "object",   "atlas",
    "sprite",        "player",     "hat",         "extra",       "color",     "shadow_color", "bold",    "italic",   "underlined",
    "strikethrough", "obfuscated", "click_event", "hover_event", "insertion", "font",
};

// TextColor.NAMED_COLORS.
struct NamedColor {
    std::string_view name;
    u32 rgb;
};
constexpr NamedColor kColors[] = {
    {"black", 0x000000},     {"dark_blue", 0x0000AA},    {"dark_green", 0x00AA00}, {"dark_aqua", 0x00AAAA},
    {"dark_red", 0xAA0000},  {"dark_purple", 0xAA00AA},  {"gold", 0xFFAA00},       {"gray", 0xAAAAAA},
    {"dark_gray", 0x555555}, {"blue", 0x5555FF},         {"green", 0x55FF55},      {"aqua", 0x55FFFF},
    {"red", 0xFF5555},       {"light_purple", 0xFF55FF}, {"yellow", 0xFFFF55},     {"white", 0xFFFFFF},
};

}  // namespace

u32 rgb_of(Color c) { return kColors[static_cast<u32>(c)].rgb; }

namespace {

enum Contents : u8 {
    kPlain,
    kTranslatable,
    kKeybindContents,
    kScoreContents,
    kSelectorContents,
    kNbtContents,
    kSpriteContents,
    kPlayerContents,
};
constexpr std::string_view kDefaultAtlas = "minecraft:blocks";  // AtlasSprite.DEFAULT_ATLAS
enum Click : u8 { kOpenUrl, kRunCommand, kSuggestCommand, kChangePage, kCopyToClipboard, kShowDialog, kCustom };
enum Hover : u8 { kShowText, kShowEntity, kShowItem };

constexpr u32 style_bit(u32 key) { return 1u << (key - kColor); }

// A component as the codec leaves it, before anything is written: what vanilla has in a
// MutableComponent. Strings stay where they are, in the document.
struct Style {
    u32 has = 0;    // style_bit of every field that is set
    u8 flags = 0;   // the values of bold .. obfuscated, bit (key - kBold)
    i8 named = -1;  // colour: an index into kColors, or -1 for `rgb`
    Click click{};  // click_event: the action...
    u32 rgb = 0;
    i32 shadow = 0;
    i32 page = 0;                            // ...and its page, or
    Tag click_value;                         // ...its url / command / value; custom: its id
    u32 click_data = 0, click_data_len = 0;  // ...show_dialog: the dialog; custom: its payload, if any - a tag, in side_
    Hover hover_kind{};                      // hover_event: the action...
    u32 hover = kNone;                       // ...show_text: the component; show_entity: its name, if it has one
    u32 hover_id = 0;                        // ...show_entity: the entity type; show_item: the item
    i32 hover_uuid[4] = {0, 0, 0, 0};        // ...show_entity: UUIDUtil.uuidToIntArray
    i32 hover_count = 1;                     // ...show_item
    u32 hover_components = 0, hover_components_len = 0;  // ...and its components: a compound's payload, in side_
    Tag insertion;
    Tag font;
};
struct Comp {
    Contents contents = kPlain;
    Tag text;       // the text, the translation key or the key binding; a score: its holder; a selector; a path; a sprite: which
    Tag fallback;   // translatable; a score: its objective; of a path: whose data, by `source`; a sprite: its atlas
    u8 source = 0;  // ...kEntity, kBlock or kStorage
    bool interpret = false, plain = false;  // ...
    u32 separator = kNone;                  // a selector's, a path's
    // ObjectContents: a player's head - its profile, a compound's payload in side_, and whether it has its hat - and what is
    // shown in the place of either by who cannot show it, a component.
    u32 player = 0, player_len = 0;
    bool hat = true;
    u32 instead = kNone;
    u32 first_arg = kNone;                        // translatable: its arguments, a chain through Arg::next
    u32 first_child = kNone, last_child = kNone;  // "extra", a chain through Comp::next
    u32 next = kNone;
    Style style;
};
struct Arg {
    Tag tag;   // a number or a string...
    u32 comp;  // ...or (not kNone) a component
    u32 next;
};

// A name and where a HashMap would put it.
struct Field {
    u32 hash;
    u32 id;
};
// String.hashCode of an ASCII name, spread as HashMap.hash spreads it.
constexpr u32 map_hash(std::string_view s) {
    u32 h = 0;
    for (const char c : s) h = 31 * h + static_cast<u8>(c);
    return h ^ (h >> 16);
}
constexpr std::array<u32, kKeyCount> kKeyHash = [] {
    std::array<u32, kKeyCount> hash{};
    for (u32 k = 0; k < kKeyCount; ++k) hash[k] = map_hash(kKeyName[k]);
    return hash;
}();
// The order in which a HashMap hands out `n` entries it was given in this order: bucket by
// bucket, the entries of a bucket in the order they came. Its table starts with 16 buckets and
// doubles when more than three quarters of it are in use. This is the order of a CompoundTag's
// entries on the wire - CompoundTag.write walks its HashMap - and so of a component's fields.
void map_order(Field* f, u32 n) {
    u32 mask = 15;
    while (n * 4 > (mask + 1) * 3) mask = mask * 2 + 1;
    for (u32 i = 1; i < n; ++i) {  // stable, and n is a handful
        const Field x = f[i];
        u32 j = i;
        for (; j > 0 && (f[j - 1].hash & mask) > (x.hash & mask); --j) f[j] = f[j - 1];
        f[j] = x;
    }
}

// ExtraCodecs.CHAT_STRING: no control characters and no section sign (StringUtil.isAllowedChatCharacter).
bool chat_string(std::string_view s) {
    for (usize i = 0; i < s.size(); ++i) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x20 || c == 0x7F || c == 0xC0) return false;  // C0 80 is U+0000
        if (c == 0xC2 && i + 1 < s.size() && static_cast<u8>(s[i + 1]) == 0xA7) return false;
    }
    return true;
}

// Util.parseAndValidateUntrustedUri is java.net.URI's parser plus "the scheme is http or
// https". The parser is not ported; this accepts the URLs it certainly accepts -
//     http(s)://host[:port][/path][?query][#fragment]
// with a host of letters, digits, '.' and '-', and the rest made of the characters RFC 2396
// allows there and well-formed %XX escapes. Anything else is for the caller to call unsupported.
bool plain_url(std::string_view s) {
    const auto lower = [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    usize i = 0;
    for (const char c : std::string_view("http")) {
        if (i >= s.size() || lower(s[i]) != c) return false;
        ++i;
    }
    if (i < s.size() && lower(s[i]) == 's') ++i;
    if (s.substr(i, 3) != "://") return false;
    i += 3;
    const usize host = i;
    while (i < s.size() && (alnum(s[i]) || s[i] == '.' || s[i] == '-')) ++i;
    if (i == host) return false;
    if (i < s.size() && s[i] == ':') {
        const usize port = ++i;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        if (i == port) return false;
    }
    // Path, query and fragment: each starts with its own character and ends at one it may not hold.
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
    const auto part = [&](std::string_view also) {
        for (; i < s.size(); ++i) {
            const char c = s[i];
            if (alnum(c) || std::string_view("-_.!~*'();:@&=+$,").find(c) != std::string_view::npos ||
                also.find(c) != std::string_view::npos)
                continue;
            if (c != '%' || i + 2 >= s.size() || !hex(s[i + 1]) || !hex(s[i + 2])) return;
            i += 2;
        }
    };
    if (i < s.size() && s[i] == '/') part("/");
    if (i < s.size() && s[i] == '?') {
        ++i;
        part("/?");
    }
    if (i < s.size() && s[i] == '#') {
        ++i;
        part("/?");
    }
    return i == s.size();
}

// Util.parseAndValidateUntrustedUri: what begins otherwise is "Missing protocol" or "Unsupported protocol", if it is one at all.
bool http(std::string_view s) {
    const auto begins = [s](std::string_view scheme) {
        return s.size() >= scheme.size() && std::equal(scheme.begin(), scheme.end(), s.begin(),
                                                       [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? b + 32 : b); });
    };
    return begins("http:") || begins("https:");
}

ItemComponents item_components = nullptr;
Dialogs dialogs = nullptr;
Compilers compilers;

class Transcoder {
  public:
    // `fill`: what stands for what is the server's to say is put in its place (text::resolve); null: it stays what it is.
    Result run(Tag in, base::ByteBuf& out, const Fill* fill = nullptr, bool partial = false) {
        clear();
        fill_ = fill;
        partial_ = partial;
        u32 root;
        const Result r = resolve(in, 0, root);
        if (r == Result::kOk) {
            nbt::Writer w(out);
            w.root(shape(root));
            emit(root, w);
        }
        fill_ = nullptr;
        partial_ = false;
        shown_.clear();
        return r;
    }

    // A style by itself: Style.Serializer.CODEC.
    Result run_style(Tag in, base::ByteBuf& out) {
        clear();
        if (in.type != nbt::kCompound) return Result::kInvalid;
        Tag f[kKeyCount];
        fields_of(in, f);
        const u32 at = add();
        if (const Result r = style(f, 0, at); r != Result::kOk) return r;
        nbt::Writer w(out);
        w.root(nbt::kCompound);
        Field fields[kKeyCount];
        const u32 n = style_fields(comps_[at], fields, 0);
        map_order(fields, n);
        for (u32 i = 0; i < n; ++i) emit_field(comps_[at], fields[i].id, w);
        w.end_compound();
        return Result::kOk;
    }

    // The fields of a click event without its action, which is `action` (ClickEvent.Action.valueCodec).
    Result run_click(Tag in, std::string_view action, base::ByteBuf& out) {
        clear();
        if (in.type != nbt::kCompound) return Result::kInvalid;
        Style s;
        if (const Result r = click_of(in, action, s); r != Result::kOk) return r;
        nbt::Writer w(out);
        if (s.click == kShowDialog) emit_click_data(s, "dialog", w);
        if (s.click == kCustom) {
            put_identifier("id", s.click_value, w);
            if (s.click_data_len != 0) emit_click_data(s, "payload", w);
        }
        emit_click_field(s, w);
        return Result::kOk;
    }

  private:
    void clear() {
        comps_.clear();
        args_.clear();
        side_.clear();
    }

    // ---- reading: ComponentSerialization.CODEC's decode

    // What is wrong with something that need not be there: of a kept tag it is not there, else all of it is wrong.
    bool left_out(Result r) const { return r == Result::kInvalid && partial_; }

    u32 add() {
        comps_.emplace_back();
        return static_cast<u32>(comps_.size() - 1);
    }
    void append_child(u32 parent, u32 child) {
        Comp& p = comps_[parent];
        if (p.first_child == kNone) {
            p.first_child = child;
        } else {
            comps_[p.last_child].next = child;
        }
        p.last_child = child;
    }

    // Codec.either(Codec.either(STRING, nonEmptyList(CODEC.listOf())), the record): a string is
    // plain text, a list is its first component with the others appended as children
    // (createFromList), a compound is the component in full.
    Result resolve(Tag in, u32 depth, u32& out) {
        if (depth > kMaxDepth) return Result::kUnsupported;
        switch (in.type) {
            case nbt::kString:
                out = add();
                comps_[out].text = in;
                return Result::kOk;
            case nbt::kList: {
                if (in.size() == 0) return Result::kInvalid;
                u32 head = kNone;
                for (const Tag e : in.elements()) {
                    u32 c;
                    if (const Result r = resolve(e, depth + 1, c); left_out(r))
                        continue;
                    else if (r != Result::kOk)
                        return r;
                    if (head == kNone) {
                        head = c;
                    } else {
                        append_child(head, c);
                    }
                }
                out = head;
                return head != kNone ? Result::kOk : Result::kInvalid;  // (ExtraCodecs.nonEmptyList, of what is left)
            }
            case nbt::kCompound: return record(in, depth, out);
            // A number is nothing; an array is a list of numbers, or an empty list.
            default: return Result::kInvalid;
        }
    }

    static void fields_of(Tag in, Tag (&f)[kKeyCount]) {
        for (const Tag e : in.entries()) {
            const std::string_view name = e.name();
            for (u32 k = 0; k < kKeyCount; ++k) {
                if (name != kKeyName[k]) continue;
                f[k] = e;  // a name read twice: the later value
                break;
            }
        }
    }

    Result record(Tag in, u32 depth, u32& out) {
        Tag f[kKeyCount];
        fields_of(in, f);
        out = add();
        if (const Result r = contents(f, depth, out); r != Result::kOk) return r;
        const Tag extra = f[kExtra];  // optionalFieldOf: absent is fine, wrong is an error
        if (extra && (extra.type != nbt::kList || extra.size() == 0) && !partial_) return Result::kInvalid;
        if (extra.type == nbt::kList) {
            for (const Tag e : extra.elements()) {
                u32 c;
                if (const Result r = resolve(e, depth + 1, c); left_out(r))
                    continue;
                else if (r != Result::kOk)
                    return r;
                append_child(out, c);
            }
        }
        return style(f, depth, out);
    }

    Result contents(const Tag* f, u32 depth, u32 index) {
        const auto plain = [&] {
            if (f[kText].type != nbt::kString) return false;
            comps_[index].contents = kPlain;
            comps_[index].text = f[kText];
            return true;
        };
        const auto keybind = [&] {
            if (f[kKeybind].type != nbt::kString) return false;
            comps_[index].contents = kKeybindContents;
            comps_[index].text = f[kKeybind];
            return true;
        };
        if (const Tag type = f[kType]) {  // StrictEither: a "type" decides, and then it has to be right
            if (type.type != nbt::kString) return Result::kInvalid;
            const std::string_view t = type.str();
            if (t == "text") return plain() ? Result::kOk : Result::kInvalid;
            if (t == "translatable") return translatable(f, depth, index);
            if (t == "keybind") return keybind() ? Result::kOk : Result::kInvalid;
            if (t == "score") return score(f, depth, index);
            if (t == "selector") return selector(f, depth, index);
            if (t == "nbt") return data(f, depth, index);
            if (t == "object") return object(f, depth, index);
            return Result::kInvalid;
        }
        // FuzzyCodec: the first type that can be read from these fields, in the order the types
        // were registered - text, translatable, keybind, score, selector, nbt, object. (Read whole:
        // "result.result().isPresent()".)
        const Whole all(*this);
        if (plain()) return Result::kOk;
        if (const Result r = translatable(f, depth, index); r != Result::kInvalid) return r;
        if (keybind()) return Result::kOk;
        if (const Result r = score(f, depth, index); r != Result::kInvalid) return r;
        if (const Result r = selector(f, depth, index); r != Result::kInvalid) return r;
        if (const Result r = data(f, depth, index); r != Result::kInvalid) return r;
        return object(f, depth, index);
    }

    // ObjectContents.MAP_CODEC: ObjectInfos.CODEC - "object" says which of the two it is, or the first that can be read:
    // AtlasSprite {atlas, sprite}, PlayerSprite {player, hat} -, and "fallback", a component.
    Result object(const Tag* f, u32 depth, u32 index) {
        const auto identifier = [](Tag t) {
            proto::Identifier id;
            return t.type == nbt::kString && proto::parse_identifier(t.str(), id);
        };
        const auto sprite = [&] {
            const bool atlas = f[kAtlas] && identifier(f[kAtlas]);
            if (!identifier(f[kSprite]) || (f[kAtlas] && !atlas && !partial_)) return Result::kInvalid;
            Comp& c = comps_[index];
            c.contents = kSpriteContents;
            c.text = f[kSprite], c.fallback = atlas ? f[kAtlas] : Tag{};
            return Result::kOk;
        };
        const auto player = [&] {
            const Tag its = f[kPlayer];
            if (!its || (f[kHat] && !f[kHat].numeric() && !partial_)) return Result::kInvalid;
            // ResolvableProfile.CODEC is what an item's `profile` is read by: the item layer has it.
            if (!item_components) return Result::kUnsupported;
            static constexpr std::string_view kProfile = "minecraft:profile";
            base::ByteBuf patch;
            nbt::Writer w(patch);
            w.root(nbt::kCompound);
            w.put_raw(kProfile, its.type, its.bytes());
            w.end_compound();
            nbt::Doc doc;
            if (doc.parse({patch.data, patch.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                return Result::kUnsupported;
            const u32 at = side_.len;
            if (const Result r = item_components(doc.root(), side_, partial_); r != Result::kOk) return r;
            if (side_.len == at + 1) return Result::kInvalid;  // (`partial`: of the profile nothing could be read)
            // (What was written is a compound of that one entry: its type, its name, its payload, and the end behind it.)
            constexpr u32 kHead = 1 + 2 + kProfile.size();
            if (side_.len < at + kHead + 2 || side_.data[at] != nbt::kCompound) return Result::kUnsupported;
            Comp& c = comps_[index];
            c.contents = kPlayerContents;
            c.player = at + kHead;
            c.player_len = side_.len - 1 - c.player;
            c.hat = !f[kHat].numeric() || f[kHat].as_double() != 0;
            return Result::kOk;
        };
        Result r;
        if (const Tag which = f[kObject]) {
            if (which.type != nbt::kString) return Result::kInvalid;
            r = which.str() == "atlas" ? sprite() : which.str() == "player" ? player() : Result::kInvalid;
        } else {
            const Whole all(*this);
            r = sprite();
            if (r == Result::kInvalid) r = player();
        }
        if (r != Result::kOk || !f[kFallback]) return r;
        u32 instead;
        if (r = resolve(f[kFallback], depth + 1, instead); r != Result::kOk) return left_out(r) ? Result::kOk : r;
        comps_[index].instead = instead;
        return Result::kOk;
    }

    // TranslatableContents.MAP_CODEC: "translate", a lenient "fallback" (a wrong one counts as
    // none), and "with" - a list whose elements are numbers and strings as they are
    // (ExtraCodecs.JAVA, filtered) or else components.
    Result translatable(const Tag* f, u32 depth, u32 index) {
        if (f[kTranslate].type != nbt::kString) return Result::kInvalid;
        const usize comps = comps_.size(), args = args_.size();
        u32 first = kNone, last = kNone;
        const Tag with = f[kWith];
        if (with && !with.collection() && !partial_) return Result::kInvalid;
        if (with.collection()) {
            for (const Tag e : with.elements()) {
                Arg a{e, kNone, kNone};
                if (!e.numeric() && e.type != nbt::kString) {
                    if (const Result r = resolve(e, depth + 1, a.comp); left_out(r)) {
                        continue;
                    } else if (r != Result::kOk) {
                        comps_.resize(comps);  // the next type gets its turn at these fields
                        args_.resize(args);
                        return r;
                    }
                }
                const u32 at = static_cast<u32>(args_.size());
                args_.push_back(a);
                if (first == kNone) {
                    first = at;
                } else {
                    args_[last].next = at;
                }
                last = at;
            }
        }
        Comp& c = comps_[index];
        c.contents = kTranslatable;
        c.text = f[kTranslate];
        c.fallback = f[kFallback].type == nbt::kString ? f[kFallback] : Tag{};
        c.first_arg = first;
        return Result::kOk;
    }

    // ScoreContents.MAP_CODEC: "score", of whom - a selector that can be read, or any other string - and which objective.
    Result score(const Tag* f, u32 depth, u32 index) {
        const Tag it = f[kScore];
        if (it.type != nbt::kCompound) return Result::kInvalid;
        const Tag name = it.get("name"), objective = it.get("objective");
        if (name.type != nbt::kString || objective.type != nbt::kString) return Result::kInvalid;
        if (!fill_) {
            Comp& c = comps_[index];
            c.contents = kScoreContents;
            c.text = name, c.fallback = objective;
            return Result::kOk;
        }
        Hole hole;
        hole.kind = Hole::kScore;
        hole.of = nbt::to_utf8(name.str()), hole.objective = nbt::to_utf8(objective.str());
        return filled(hole, depth, index);
    }

    // ComponentContents.resolve, of what the server says: another component - its contents, its children and its style, over
    // which this one's are laid. What is in that one stays as it is: a format may hold a score itself, and that one nobody
    // resolves; and what data says is a text has been resolved by whoever reads it.
    Result filled(const Hole& hole, u32 depth, u32 index) {
        Shown& shown = shown_.emplace_back();
        (*fill_)(hole, shown.bytes);
        if (shown.doc.parse({shown.bytes.data, shown.bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            !shown.doc.plain_strings())
            return Result::kUnsupported;
        const Fill* const fill = std::exchange(fill_, nullptr);
        u32 c;
        const Result r = resolve(shown.doc.root(), depth + 1, c);
        fill_ = fill;
        if (r != Result::kOk) return r;
        const Comp it_is = comps_[c];
        comps_[index] = it_is;
        comps_[index].next = kNone;
        return Result::kOk;
    }

    // A separator as it is written: a component of its own, resolved where the rest is. `out`: its tag, for whoever fills in.
    Result separator(Tag tag, u32 depth, u32& at, std::vector<u8>& out) {
        if (const Result r = resolve(tag, depth + 1, at); r != Result::kOk) return r;
        if (!fill_) return Result::kOk;
        base::ByteBuf its;
        nbt::Writer w(its);
        w.root(shape(at));
        emit(at, w);
        out.assign(its.data, its.data + its.len);
        return Result::kOk;
    }

    // SelectorContents.MAP_CODEC: "selector" (EntitySelector.COMPILABLE_CODEC: a string that is read as one, whole), an optional
    // "separator" - wrong, an error.
    Result selector(const Tag* f, u32 depth, u32 index) {
        if (f[kSelector].type != nbt::kString) return Result::kInvalid;
        if (!compilers.selector) return Result::kUnsupported;
        Hole hole;
        hole.kind = Hole::kSelector;
        hole.of = nbt::to_utf8(f[kSelector].str());
        if (!compilers.selector(hole.of)) return Result::kInvalid;
        u32 between = kNone;
        const usize comps = comps_.size();
        if (f[kSeparator])
            if (const Result r = separator(f[kSeparator], depth, between, hole.separator); r != Result::kOk) {
                comps_.resize(comps), between = kNone;
                if (!left_out(r)) return r;
                hole.separator.clear();
            }
        if (fill_) return filled(hole, depth, index);
        Comp& c = comps_[index];
        c.contents = kSelectorContents;
        c.text = f[kSelector], c.separator = between;
        return Result::kOk;
    }

    // NbtContents.MAP_CODEC: "nbt", a path; "interpret" and "plain", each lenient, and not both; a lenient "separator"; and whose
    // data (DataSources.CODEC, as the types of a component are told apart: by "source", or by the first that can be read).
    Result data(const Tag* f, u32 depth, u32 index) {
        if (f[kNbt].type != nbt::kString) return Result::kInvalid;
        if (!compilers.path || !compilers.selector || !compilers.position) return Result::kUnsupported;
        Hole hole;
        hole.kind = Hole::kData;
        hole.of = nbt::to_utf8(f[kNbt].str());
        if (!compilers.path(hole.of)) return Result::kInvalid;
        hole.interpret = f[kInterpret].numeric() && f[kInterpret].as_bool();
        hole.plain = f[kPlainKey].numeric() && f[kPlainKey].as_bool();
        if (hole.interpret && hole.plain) return Result::kInvalid;
        const auto is_one = [&](u32 key) {
            if (f[key].type != nbt::kString) return false;
            hole.where = nbt::to_utf8(f[key].str());
            proto::Identifier id;
            return key == kEntity  ? compilers.selector(hole.where)
                   : key == kBlock ? compilers.position(hole.where)
                                   : proto::parse_identifier(hole.where, id);
        };
        u32 source = kNone;
        if (const Tag named = f[kSource]) {
            if (named.type != nbt::kString) return Result::kInvalid;
            for (const u32 key : {kEntity, kBlock, kStorage})
                if (named.str() == kKeyName[key] && is_one(key)) source = key;
        } else {
            for (const u32 key : {kEntity, kBlock, kStorage})
                if (source == kNone && is_one(key)) source = key;
        }
        if (source == kNone) return Result::kInvalid;
        hole.source = source == kEntity ? Hole::kEntity : source == kBlock ? Hole::kBlock : Hole::kStorage;
        u32 between = kNone;
        const usize comps = comps_.size();
        if (f[kSeparator]) {
            const Whole all(*this);  // (lenientOptionalFieldOf: one with a mistake in it is none)
            if (const Result r = separator(f[kSeparator], depth, between, hole.separator); r != Result::kOk) {
                comps_.resize(comps), between = kNone;
                if (r != Result::kInvalid) return r;
                hole.separator.clear();
            }
        }
        if (fill_) return filled(hole, depth, index);
        Comp& c = comps_[index];
        c.contents = kNbtContents;
        c.text = f[kNbt], c.fallback = f[source], c.source = static_cast<u8>(source), c.separator = between;
        c.interpret = hole.interpret, c.plain = hole.plain;
        return Result::kOk;
    }

    // Style.applyTo: what `over` does not say is what `under` does.
    static void lay_over(Style& over, const Style& under) {
        const u32 only = under.has & ~over.has;
        const auto takes = [&](u32 key) { return (only & style_bit(key)) != 0; };
        if (takes(kColor)) over.named = under.named, over.rgb = under.rgb;
        if (takes(kShadowColor)) over.shadow = under.shadow;
        for (u32 k = kBold; k <= kObfuscated; ++k)
            if (takes(k)) over.flags |= static_cast<u8>(under.flags & (1u << (k - kBold)));
        if (takes(kClickEvent))
            over.click = under.click, over.click_value = under.click_value, over.page = under.page,
            over.click_data = under.click_data, over.click_data_len = under.click_data_len;
        if (takes(kHoverEvent)) {
            over.hover_kind = under.hover_kind, over.hover = under.hover, over.hover_id = under.hover_id;
            std::copy_n(under.hover_uuid, 4, over.hover_uuid);
            over.hover_count = under.hover_count, over.hover_components = under.hover_components;
            over.hover_components_len = under.hover_components_len;
        }
        if (takes(kInsertion)) over.insertion = under.insertion;
        if (takes(kFont)) over.font = under.font;
        over.has |= only;
    }

    // Style.Serializer.MAP_CODEC: every field optional, and an error when it is there and wrong.
    Result style(const Tag* f, u32 depth, u32 index) {
        Style s;
        for (u32 k = kColor; k <= kFont; ++k) {
            if (!f[k]) continue;
            if (const Result r = style_field(k, f[k], depth, s); r == Result::kOk)
                s.has |= style_bit(k);
            else if (!left_out(r))
                return r;
        }
        lay_over(s, comps_[index].style);  // (which has none, but where something was put in a score's place)
        comps_[index].style = s;
        return Result::kOk;
    }

    // ExtraCodecs.ARGB_COLOR_CODEC: an int, or four floats of 0..1 - red, green, blue, and how opaque (ARGB.colorFromFloat).
    Result shadow(Tag t, Style& s) const {
        if (t.numeric()) return s.shadow = t.as_int(), Result::kOk;
        if (!t.collection()) return Result::kInvalid;
        float part[4];
        u32 n = 0;
        for (const Tag e : t.elements()) {
            if (!e.numeric()) {
                if (partial_) continue;
                return Result::kInvalid;
            }
            if (n < 4) part[n] = e.as_float();
            ++n;
        }
        if (n < 4 || (n > 4 && !partial_)) return Result::kInvalid;  // (Util.fixedSize: of too many the first)
        const auto channel = [](float v) { return static_cast<u32>(proto::floor_int(static_cast<double>(v * 255.0f))) & 0xFF; };
        s.shadow = static_cast<i32>(channel(part[3]) << 24 | channel(part[0]) << 16 | channel(part[1]) << 8 | channel(part[2]));
        return Result::kOk;
    }

    Result style_field(u32 key, Tag t, u32 depth, Style& s) {
        switch (key) {
            case kColor: return t.type == nbt::kString ? color(t.str(), s) : Result::kInvalid;
            case kShadowColor: return shadow(t, s);
            case kClickEvent: return click(t, s);
            case kHoverEvent: return hover(t, depth, s);
            case kInsertion: s.insertion = t; return t.type == nbt::kString ? Result::kOk : Result::kInvalid;
            case kFont: {  // FontDescription.CODEC: an Identifier
                proto::Identifier id;
                s.font = t;
                return t.type == nbt::kString && proto::parse_identifier(t.str(), id) ? Result::kOk : Result::kInvalid;
            }
            default:  // bold .. obfuscated: Codec.BOOL of a tag - any number, true unless zero
                if (!t.numeric()) return Result::kInvalid;
                s.flags |= static_cast<u8>((t.as_double() != 0) << (key - kBold));
                return Result::kOk;
        }
    }

    // TextColor.parseColor: a name, or '#' and what Integer.parseInt(s, 16) makes of the rest -
    // a sign is allowed, digits of any length, the value 0 .. 0xFFFFFF.
    static Result color(std::string_view text, Style& s) {
        if (text.empty() || text[0] != '#') {
            for (u32 i = 0; i < std::size(kColors); ++i) {
                if (text != kColors[i].name) continue;
                s.named = static_cast<i8>(i);
                return Result::kOk;
            }
            return Result::kInvalid;
        }
        usize i = 1;
        const bool negative = i < text.size() && text[i] == '-';
        if (i < text.size() && (text[i] == '-' || text[i] == '+')) ++i;
        if (i == text.size()) return Result::kInvalid;
        u32 value = 0;
        for (; i < text.size(); ++i) {
            const u8 c = static_cast<u8>(text[i]);
            if (c >= 0x80) return Result::kUnsupported;  // Character.digit reads the digits of every script
            const u32 digit = c >= '0' && c <= '9'                     ? c - '0'
                              : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10
                                                                       : 16;
            if (digit == 16) return Result::kInvalid;
            value = value * 16 + digit;
            if (value > 0xFFFFFF) return Result::kInvalid;  // out of range, or soon too long for an int
        }
        if (negative && value != 0) return Result::kInvalid;
        s.named = -1;
        s.rgb = value;
        return Result::kOk;
    }

    // ClickEvent.CODEC: "action" picks the record. open_file exists and is refused (not
    // allowed from a server: ClickEvent.Action.filterForSerialization).
    Result click(Tag t, Style& s) {
        if (t.type != nbt::kCompound) return Result::kInvalid;
        const Tag action = t.get("action");
        return action.type == nbt::kString ? click_of(t, action.str(), s) : Result::kInvalid;
    }
    // ...the record of the action `a`, whose fields are among those of `t`.
    Result click_of(Tag t, std::string_view a, Style& s) {
        const auto string = [&](std::string_view key, Click what) {
            s.click = what;
            s.click_value = t.get(key);
            return s.click_value.type == nbt::kString;
        };
        if (a == "open_url") {
            if (!string("url", kOpenUrl)) return Result::kInvalid;
            if (plain_url(s.click_value.str())) return Result::kOk;
            return http(s.click_value.str()) ? Result::kUnsupported : Result::kInvalid;
        }
        if (a == "run_command" || a == "suggest_command") {
            return string("command", a[0] == 'r' ? kRunCommand : kSuggestCommand) && chat_string(s.click_value.str())
                       ? Result::kOk
                       : Result::kInvalid;
        }
        if (a == "copy_to_clipboard") return string("value", kCopyToClipboard) ? Result::kOk : Result::kInvalid;
        if (a == "change_page") {  // ExtraCodecs.POSITIVE_INT
            const Tag page = t.get("page");
            if (!page.numeric() || page.as_int() < 1) return Result::kInvalid;
            s.click = kChangePage;
            s.page = page.as_int();
            return Result::kOk;
        }
        if (a == "show_dialog") {  // Dialog.CODEC, which is the item layer's to read
            const Tag dialog = t.get("dialog");
            if (!dialog) return Result::kInvalid;
            if (!dialogs) return Result::kUnsupported;
            s.click = kShowDialog;
            s.click_data = side_.len;
            if (const Result r = dialogs(dialog, side_); r != Result::kOk) return r;
            s.click_data_len = side_.len - s.click_data;
            return Result::kOk;
        }
        if (a == "custom") {  // an Identifier, and any tag (ExtraCodecs.NBT), which is passed on as it is
            proto::Identifier id;
            s.click = kCustom;
            s.click_value = t.get("id");
            if (s.click_value.type != nbt::kString || !proto::parse_identifier(s.click_value.str(), id)) return Result::kInvalid;
            if (const Tag payload = t.get("payload")) {
                s.click_data = side_.len;
                nbt::Writer(side_).root(payload.type);
                nbt::write_map_order(payload, side_);
                s.click_data_len = side_.len - s.click_data;
            }
            return Result::kOk;
        }
        return Result::kInvalid;
    }

    // HoverEvent.CODEC.
    Result hover(Tag t, u32 depth, Style& s) {
        if (t.type != nbt::kCompound) return Result::kInvalid;
        const Tag action = t.get("action");
        if (action.type != nbt::kString) return Result::kInvalid;
        const std::string_view a = action.str();
        if (a == "show_text") {
            const Tag value = t.get("value");
            s.hover_kind = kShowText;
            return value ? resolve(value, depth + 1, s.hover) : Result::kInvalid;
        }
        // A registry entry by name; one that is not in the registry is an error to vanilla too
        // (it throws the sender out: tools/vanilla/component_probe.py).
        char full[320];
        const auto named = [&](Tag id) -> std::string_view {
            proto::Identifier parsed;
            if (id.type != nbt::kString || !proto::parse_identifier(id.str(), parsed) || parsed.size() > sizeof full) return {};
            return {full, static_cast<usize>(reinterpret_cast<char*>(parsed.put(reinterpret_cast<u8*>(full))) - full)};
        };
        if (a == "show_entity") {  // HoverEvent.EntityTooltipInfo.CODEC: id, uuid, an optional name
            const std::string_view type = named(t.get("id"));
            if (type.empty()) return Result::kInvalid;
            s.hover_kind = kShowEntity;
            s.hover_id = world::find_entity_type(type);
            if (s.hover_id == world::kNoId) return Result::kInvalid;
            // UUIDUtil.LENIENT_CODEC: four ints (an array, or a list of numbers), or a string -
            // of which only the form UUID.toString writes is read here.
            const Tag uuid = t.get("uuid");
            if (uuid.type == nbt::kString) {
                const std::string_view text = uuid.str();
                // (UUID.fromString throws: more than 36 characters, not four "-", a letter that is no digit.)
                const auto may_be = [](char c) {
                    return static_cast<u8>(c) >= 0x80 || (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') ||
                           c == '-' || c == '+';
                };
                if (text.size() > 36 || std::count(text.begin(), text.end(), '-') != 4 ||
                    !std::all_of(text.begin(), text.end(), may_be))
                    return Result::kInvalid;
                if (text.size() != 36) return Result::kUnsupported;
                u32 part = 0, digits = 0;
                for (u32 i = 0; i < 36; ++i) {
                    const u8 c = static_cast<u8>(text[i]);
                    if (i == 8 || i == 13 || i == 18 || i == 23) {
                        if (c != '-') return Result::kUnsupported;
                        continue;
                    }
                    const u32 digit = c >= '0' && c <= '9'                     ? c - '0'
                                      : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10
                                                                               : 16;
                    if (digit == 16) return Result::kUnsupported;
                    part = part << 4 | digit;
                    if (++digits % 8 == 0) s.hover_uuid[digits / 8 - 1] = static_cast<i32>(part);
                }
            } else if (uuid.type == nbt::kIntArray || uuid.type == nbt::kList) {
                if (uuid.size() < 4 || (uuid.size() > 4 && !partial_)) return Result::kInvalid;
                u32 i = 0;
                for (const Tag e : uuid.elements()) {
                    if (!e.numeric()) return Result::kInvalid;
                    if (i < 4) s.hover_uuid[i++] = e.as_int();  // (Util.fixedSize: of too many the first)
                }
            } else {
                return uuid ? Result::kUnsupported : Result::kInvalid;
            }
            const Tag name = t.get("name");
            // (ComponentUtils.resolveStyle: "hoverEvent instanceof HoverEvent.ShowText" - no score in any other is resolved)
            const Fill* const fill = std::exchange(fill_, nullptr);
            const Result r = name ? resolve(name, depth + 1, s.hover) : Result::kOk;
            fill_ = fill;
            if (!left_out(r)) return r;
            s.hover = kNone;
            return Result::kOk;
        }
        if (a == "show_item") {  // ItemStackTemplate.MAP_CODEC: id, count (1..99, 1 if absent), components
            const std::string_view item = named(t.get("id"));
            if (item.empty()) return Result::kInvalid;
            s.hover_kind = kShowItem;
            s.hover_id = world::find_item(item);
            if (s.hover_id == world::kNoId || s.hover_id == 0) return Result::kInvalid;  // Item.CODEC: not air either
            if (const Tag count = t.get("count")) {
                const bool one = count.numeric() && count.as_int() >= 1 && count.as_int() <= 99;
                if (!one && !partial_) return Result::kInvalid;
                if (one) s.hover_count = count.as_int();
            }
            // A stack with components: DataComponentPatch.CODEC, which is the item layer's to read.
            if (const Tag components = t.get("components")) {
                if (components.type != nbt::kCompound && !partial_) return Result::kInvalid;
                if (components.type == nbt::kCompound && components.size() != 0) {
                    if (!item_components) return Result::kUnsupported;
                    const u32 at = side_.len;
                    if (const Result r = item_components(components, side_, partial_); r != Result::kOk) return r;
                    s.hover_components = at;
                    s.hover_components_len = side_.len - at;
                }
            }
            return Result::kOk;
        }
        return Result::kInvalid;
    }

    // ---- writing: ComponentSerialization.CODEC's encode, then CompoundTag.write

    // Component.tryCollapseToString: plain text without children or style is written as a string.
    nbt::Type shape(u32 index) const {
        const Comp& c = comps_[index];
        return c.contents == kPlain && c.first_child == kNone && c.style.has == 0 ? nbt::kString : nbt::kCompound;
    }

    // The payload of the component's tag.
    void emit(u32 index, nbt::Writer& w) const {
        const Comp& c = comps_[index];
        if (shape(index) == nbt::kString) return w.put_string_raw(c.text.str());
        Field fields[kKeyCount];
        u32 n = 0;
        const auto field = [&](u32 key) { fields[n++] = {kKeyHash[key], key}; };
        // In the order the record writes them, which is the order the map receives them in.
        if (c.contents == kTranslatable) {
            field(kTranslate);
            if (c.fallback) field(kFallback);
            if (c.first_arg != kNone) field(kWith);
        } else if (c.contents == kSelectorContents) {
            field(kSelector);
            if (c.separator != kNone) field(kSeparator);
        } else if (c.contents == kNbtContents) {
            field(kNbt);
            if (c.interpret) field(kInterpret);
            if (c.plain) field(kPlainKey);
            if (c.separator != kNone) field(kSeparator);
            field(c.source);
        } else if (c.contents == kSpriteContents) {
            if (c.fallback && !default_atlas(c.fallback)) field(kAtlas);
            field(kSprite);
            if (c.instead != kNone) field(kFallback);
        } else if (c.contents == kPlayerContents) {
            field(kPlayer);
            if (!c.hat) field(kHat);
            if (c.instead != kNone) field(kFallback);
        } else {
            field(c.contents == kPlain ? kText : c.contents == kScoreContents ? kScore : kKeybind);
        }
        if (c.first_child != kNone) field(kExtra);
        n = style_fields(c, fields, n);
        map_order(fields, n);
        for (u32 i = 0; i < n; ++i) emit_field(c, fields[i].id, w);
        w.end_compound();
    }

    static u32 style_fields(const Comp& c, Field* fields, u32 n) {
        for (u32 k = kColor; k <= kFont; ++k)
            if (c.style.has & style_bit(k)) fields[n++] = {kKeyHash[k], k};
        return n;
    }

    void emit_field(const Comp& c, u32 key, nbt::Writer& w) const {
        const std::string_view name = kKeyName[key];
        switch (key) {
            case kText:
            case kTranslate:
            case kKeybind:
            case kSelector:
            case kNbt: w.put_string_raw(name, c.text.str()); break;
            case kInterpret:
            case kPlainKey: w.put_byte(name, 1); break;
            case kSeparator:
                w.entry(shape(c.separator), name);
                emit(c.separator, w);
                break;
            case kEntity:
            case kBlock: w.put_string_raw(name, c.fallback.str()); break;
            case kStorage: put_identifier(name, c.fallback, w); break;
            case kFallback:
                if (c.instead == kNone) {
                    w.put_string_raw(name, c.fallback.str());
                } else {
                    w.buf().commit(put_tag_header(w.buf().reserve(3 + name.size()), shape(c.instead), name));
                    emit(c.instead, w);
                }
                break;
            case kAtlas: put_identifier(name, c.fallback, w); break;
            case kSprite: put_identifier(name, c.text, w); break;
            case kPlayer:
                w.entry(nbt::kCompound, name);
                w.put_raw({side_.data + c.player, c.player_len});
                break;
            case kHat: w.put_byte(name, 0); break;
            case kWith: emit_args(c, w); break;
            case kScore:  // ("name" lies before "objective" in the map: below)
                w.begin_compound(name);
                w.put_string_raw("name", c.text.str());
                w.put_string_raw("objective", c.fallback.str());
                w.end_compound();
                break;
            case kExtra: emit_children(c, w); break;
            case kColor: emit_color(c.style, w); break;
            case kShadowColor: w.put_int(name, c.style.shadow); break;
            case kClickEvent: emit_click(c.style, w); break;
            case kHoverEvent: emit_hover(c.style, w); break;
            case kInsertion: w.put_string_raw(name, c.style.insertion.str()); break;
            case kFont: put_identifier(name, c.style.font, w); break;
            default: w.put_byte(name, static_cast<i8>((c.style.flags >> (key - kBold)) & 1)); break;  // bold .. obfuscated
        }
    }

    // Identifier.toString: always with its namespace. One that is too long for a string of a tag with that before it - it was not
    // without - is written as nothing (NbtIo.StringFallbackDataOutput.writeUTF: 'super.writeUTF("")').
    static void put_identifier(std::string_view name, Tag value, nbt::Writer& w) {
        proto::Identifier id;
        proto::parse_identifier(value.str(), id);
        const usize size = id.size() <= nbt::kMaxStringBytes ? id.size() : 0;
        u8* p = put_tag_header(w.buf().reserve(3 + name.size() + 2 + size), nbt::kString, name);
        store_be16(p, static_cast<u16>(size));
        w.buf().commit(size != 0 ? id.put(p + 2) : p + 2);
    }

    static bool default_atlas(Tag atlas) {
        proto::Identifier id;
        char full[kDefaultAtlas.size()];
        if (!proto::parse_identifier(atlas.str(), id) || id.size() != sizeof full) return false;
        id.put(reinterpret_cast<u8*>(full));
        return std::string_view(full, sizeof full) == kDefaultAtlas;
    }

    static u8* put_tag_header(u8* p, nbt::Type type, std::string_view name) {
        *p = type;
        store_be16(p + 1, static_cast<u16>(name.size()));
        copy_bytes(p + 3, name.data(), name.size());
        return p + 3 + name.size();
    }

    // An element of a list whose type is `of`: as it is, or - a string or a number in a list
    // that also holds compounds - inside {"": x} (ListTag.wrapIfNeeded).
    template <class Payload>
    static void element(nbt::Writer& w, nbt::Type of, nbt::Type type, Payload&& payload) {
        if (of != type) {
            const u8 head[3] = {type, 0, 0};
            w.put_raw(head);
            payload();
            w.end_compound();
        } else {
            payload();
        }
    }
    // ListTag.identifyRawElementType over the elements seen so far.
    static void mix(nbt::Type& of, nbt::Type type) { of = of == nbt::kEnd || of == type ? type : nbt::kCompound; }

    void emit_children(const Comp& c, nbt::Writer& w) const {
        nbt::Type of = nbt::kEnd;
        u32 count = 0;
        for (u32 i = c.first_child; i != kNone; i = comps_[i].next, ++count) mix(of, shape(i));
        w.begin_list(kKeyName[kExtra], of, count);
        for (u32 i = c.first_child; i != kNone; i = comps_[i].next) element(w, of, shape(i), [&] { emit(i, w); });
    }

    void emit_args(const Comp& c, nbt::Writer& w) const {
        const auto type = [&](const Arg& a) { return a.comp == kNone ? a.tag.type : shape(a.comp); };
        nbt::Type of = nbt::kEnd;
        u32 count = 0;
        for (u32 i = c.first_arg; i != kNone; i = args_[i].next, ++count) mix(of, type(args_[i]));
        w.begin_list(kKeyName[kWith], of, count);
        for (u32 i = c.first_arg; i != kNone; i = args_[i].next) {
            const Arg& a = args_[i];
            element(w, of, type(a), [&] {
                if (a.comp != kNone) {
                    emit(a.comp, w);
                } else {
                    w.put_raw(a.tag.bytes());
                }
            });
        }
    }

    // TextColor.serialize: its name if it was given by name, "#RRGGBB" otherwise.
    static void emit_color(const Style& s, nbt::Writer& w) {
        if (s.named >= 0) return w.put_string_raw(kKeyName[kColor], kColors[s.named].name);
        char hex[7] = {'#'};
        for (u32 i = 0; i < 6; ++i) hex[1 + i] = "0123456789ABCDEF"[(s.rgb >> (20 - 4 * i)) & 15];
        w.put_string_raw(kKeyName[kColor], {hex, 7});
    }

    // The fields of a hover event in the order of its HashMap: every name in a bucket of its own
    // (see the static_assert below), so the order in which the codec hands them over is not asked.
    void emit_hover(const Style& s, nbt::Writer& w) const {
        w.begin_compound(kKeyName[kHoverEvent]);
        const auto component = [&](std::string_view field) {
            w.buf().commit(put_tag_header(w.buf().reserve(3 + field.size()), shape(s.hover), field));
            emit(s.hover, w);
        };
        switch (s.hover_kind) {
            case kShowText:  // action, value
                w.put_string_raw("action", "show_text");
                component("value");
                break;
            case kShowEntity:  // name, action, id, uuid
                if (s.hover != kNone) component("name");
                w.put_string_raw("action", "show_entity");
                w.put_string_raw("id", world::entity_type_name(s.hover_id));
                w.put_int_array("uuid", s.hover_uuid);
                break;
            case kShowItem:                        // components (if it has any), count (unless 1), action, id
                if (s.hover_components_len > 1) {  // (more than the end of an empty compound)
                    w.entry(nbt::kCompound, "components");
                    w.put_raw({side_.data + s.hover_components, s.hover_components_len});
                }
                if (s.hover_count != 1) w.put_int("count", s.hover_count);
                w.put_string_raw("action", "show_item");
                w.put_string_raw("id", world::item_name(s.hover_id));
                break;
        }
        w.end_compound();
    }

    // {action: ..., <the action's field>: ...}: "action" lands in an earlier bucket than any of them - but for a dialog and
    // a payload, which come before it.
    void emit_click(const Style& s, nbt::Writer& w) const {
        static constexpr std::string_view kAction[] = {"open_url",          "run_command", "suggest_command", "change_page",
                                                       "copy_to_clipboard", "show_dialog", "custom"};
        w.begin_compound(kKeyName[kClickEvent]);
        if (s.click == kShowDialog) emit_click_data(s, "dialog", w);
        if (s.click == kCustom && s.click_data_len != 0) emit_click_data(s, "payload", w);
        w.put_string_raw("action", kAction[s.click]);
        if (s.click == kCustom)
            put_identifier("id", s.click_value, w);
        else if (s.click != kShowDialog)
            emit_click_field(s, w);
        w.end_compound();
    }
    void emit_click_data(const Style& s, std::string_view name, nbt::Writer& w) const {
        w.put_raw(name, static_cast<nbt::Type>(side_.data[s.click_data]), {side_.data + s.click_data + 1, s.click_data_len - 1});
    }
    // ...the one field of the others.
    static void emit_click_field(const Style& s, nbt::Writer& w) {
        switch (s.click) {
            case kOpenUrl: w.put_string_raw("url", s.click_value.str()); break;
            case kRunCommand:
            case kSuggestCommand: w.put_string_raw("command", s.click_value.str()); break;
            case kChangePage: w.put_int("page", s.page); break;
            case kCopyToClipboard: w.put_string_raw("value", s.click_value.str()); break;
            case kShowDialog:
            case kCustom: break;
        }
    }

    std::vector<Comp> comps_;
    std::vector<Arg> args_;
    base::ByteBuf side_;  // what the item layer wrote for the stacks and the dialogs that are shown; what a click hands over
    // text::resolve: what is put in the place of what is not said, for as long as the tags of it are read.
    struct Shown {
        base::ByteBuf bytes;
        nbt::Doc doc;
    };
    const Fill* fill_ = nullptr;
    std::deque<Shown> shown_;
    bool partial_ = false;
    // While there is one, what is read is right as a whole or none.
    struct Whole {
        Transcoder& of;
        const bool was;
        explicit Whole(Transcoder& t) : of(t), was(std::exchange(t.partial_, false)) {}
        ~Whole() { of.partial_ = was; }
        Whole(const Whole&) = delete;
    };
};

// "action" before the field of every click and hover event, but for two: emit_click and emit rely on it.
constexpr u32 bucket16(std::string_view s) { return map_hash(s) & 15; }
static_assert(bucket16("action") < bucket16("url") && bucket16("action") < bucket16("command") &&
              bucket16("action") < bucket16("page") && bucket16("action") < bucket16("value") &&
              bucket16("dialog") < bucket16("action") && bucket16("payload") < bucket16("action") &&
              bucket16("action") < bucket16("id"));
static_assert(bucket16("name") < bucket16("objective"));
// ...and the fields of show_entity and show_item, as emit_hover writes them.
static_assert(bucket16("name") < bucket16("action") && bucket16("action") < bucket16("id") && bucket16("id") < bucket16("uuid") &&
              bucket16("count") < bucket16("action") && bucket16("components") < bucket16("count"));

// One a level: the components of an item that a hover event shows, and a dialog that a click opens, hold text components of
// their own, read while the one around them is - and what data says is a text is resolved while the one that shows it is, and may
// show data itself. (Vanilla goes on for a hundred components in one another.)
constexpr u32 kMaxLevels = 12;
thread_local Transcoder transcoders[kMaxLevels];
thread_local u32 level = 0;

}  // namespace

void set_item_components(ItemComponents codec) { item_components = codec; }
void set_dialogs(Dialogs codec) { dialogs = codec; }
void set_compilers(const Compilers& all) { compilers = all; }

namespace {

template <class Run>
Result at_level(nbt::Tag tag, Run&& run) {
    // Names and strings are compared and copied as bytes: that is only right for the bytes Java
    // itself writes (see nbt::Doc::plain_strings).
    if (!tag.doc || !tag.doc->plain_strings() || level == kMaxLevels) return Result::kUnsupported;
    const Result r = run(transcoders[level++]);
    --level;
    return r;
}

}  // namespace

Result transcode(nbt::Tag tag, base::ByteBuf& out, bool partial) {
    return at_level(tag, [&](Transcoder& t) { return t.run(tag, out, nullptr, partial); });
}
Result transcode_style(nbt::Tag tag, base::ByteBuf& out) {
    return at_level(tag, [&](Transcoder& t) { return t.run_style(tag, out); });
}

Result transcode_click(nbt::Tag tag, std::string_view action, base::ByteBuf& out) {
    return at_level(tag, [&](Transcoder& t) { return t.run_click(tag, action, out); });
}

bool needs_resolving(std::span<const u8> component) {
    // (By the names of the three contents, wherever they stand in it: a text that says "score" is looked at as well.)
    for (const std::string_view word : {std::string_view("score"), std::string_view("selector"), std::string_view("nbt")})
        if (std::search(component.begin(), component.end(), word.begin(), word.end()) != component.end()) return true;
    return false;
}
Result resolve(nbt::Tag tag, const Fill& fill, base::ByteBuf& out) {
    return at_level(tag, [&](Transcoder& t) { return t.run(tag, out, &fill); });
}

}  // namespace text
