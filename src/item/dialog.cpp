// SPDX-License-Identifier: GPL-3.0-or-later
// Dialog.CODEC and DIRECT_CODEC of the 26.3 jar, and those of everything a dialog is made of: CommonDialogData, NoticeDialog,
// ConfirmationDialog, MultiActionDialog, DialogListDialog, ServerLinksDialog; ActionButton, CommonButtonData; PlainMessage,
// ItemBody; Input, BooleanInput, NumberRangeInput, SingleOptionInput, TextInput; Action, StaticAction, CommandTemplate,
// CustomAll, ParsedTemplate.
//
// Every record is written as it is read, field by field in the order of its codec's group() - a field that is as its default is
// left out, as optionalFieldOf(name, default) does - and what a dispatch reads by comes last ("type": KeyDispatchCodec.encode
// has the value's own fields first). That is the order in which vanilla puts the entries into its tags' HashMaps, and
// nbt::write_map_order makes the order they come out in of it, once, of the whole.
#include "item/dialog.hpp"

#include <algorithm>
#include <cfloat>
#include <utility>
#include <vector>

#include "item/codec.hpp"
#include "nbt/ops.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"

namespace item {

using nbt::Tag;
using text::Result;

std::span<const std::string_view> dialog_names() { return proto::reg::dialog::names(); }
i32 find_dialog(std::string_view id) {
    const auto names = dialog_names();
    const auto at = std::find(names.begin(), names.end(), id);
    return at == names.end() ? -1 : static_cast<i32>(at - names.begin());
}

namespace {

constexpr Result kOk = Result::kOk, kBad = Result::kInvalid, kNotRead = Result::kUnsupported;
constexpr i32 kMostWidth = 1024;  // Dialog.WIDTH_CODEC: intRange(1, 1024)
constexpr i32 kAnyMost = 0x7FFFFFFF;
// ExtraCodecs.POSITIVE_INT is all that vanilla asks of `columns` - and a client makes an array of that many ints for a last row
// that is not full (DialogScreen.packControlsIntoColumns, GridLayout.arrangeElements: "new int[maxColumn + 1]"): with 2147483647
// it is gone. Whoever writes a dialog may open it for somebody else, so here there is an end. (Of the other numbers none is made
// or counted by: `max_length` and `max_lines` are only compared with, and 2147483647 of either says "no limit"; the widths
// and heights have ends of vanilla's own.)
constexpr i32 kMostColumns = 1024;

// Identifier.read: in full, or nothing where it is none.
std::string identifier_of(std::string_view written) {
    proto::Identifier id;
    if (!proto::parse_identifier(written, id)) return {};
    std::string full(id.ns);
    full += ':';
    full += id.path;
    return full;
}

// How many dialogs lie about the one that is being read, on this thread: one in a list, one that a button opens, one that a
// word in a text opens.
thread_local u32 nested = 0;

class Reading {
  public:
    Reading(base::ByteBuf& out, std::string* why) : b_(out), w_(out), why_(why) {}

    // The entries of the dialog `t` into the compound that is open.
    Result dialog(Tag t) {
        if (nested == kMostNested) return no(kNotRead, "It has dialogs in dialogs, deeper than this server reads");
        ++nested;
        const Result r = dialog_of(t);
        --nested;
        return r;
    }

  private:
    // The first thing that is wrong is what is said.
    Result no(Result r, std::string_view what) {
        if (why_ && why_->empty()) *why_ = what;
        return r;
    }
    Result bad(std::string_view what, std::string_view name = {}) {
        return no(kBad, name.empty() ? std::string(what) : std::string(what) + " '" + std::string(name) + "'");
    }

    // ---- fields

    // `name` as the text component it is to be; `needed`: fieldOf, else optionalFieldOf.
    Result component(Tag record, std::string_view name, bool needed) {
        const Tag t = record.get(name);
        if (!t) return needed ? bad("There is no", name) : kOk;
        return component_as(t, name);
    }
    Result component_as(Tag t, std::string_view name) {
        base::ByteBuf text;
        const Result r = text::transcode(t, text);
        if (r == kNotRead) return no(r, "It has a text component this server does not read, '" + std::string(name) + "'");
        if (r != kOk) return bad("Not a text component:", name);
        w_.put_raw(name, static_cast<nbt::Type>(text.data[0]), {text.data + 1, text.len - 1});
        return kOk;
    }
    // Codec.INT within `least` and `most`, or `otherwise`.
    Result number(Tag record, std::string_view name, i32 least, i32 most, i32 otherwise) {
        const Tag t = record.get(name);
        if (!t) return kOk;
        if (!t.numeric() || t.as_int() < least || t.as_int() > most) return bad("Not a number that may be:", name);
        if (t.as_int() != otherwise) w_.put_int(name, t.as_int());
        return kOk;
    }
    // Codec.BOOL, or `otherwise`. `is`: what it is.
    Result flag(Tag record, std::string_view name, bool otherwise, bool* is = nullptr) {
        const Tag t = record.get(name);
        if (is) *is = otherwise;
        if (!t) return kOk;
        if (!t.numeric()) return bad("Neither true nor false:", name);
        if (is) *is = t.as_bool();
        if (t.as_bool() != otherwise) w_.put_byte(name, t.as_bool());
        return kOk;
    }
    // Codec.STRING, or `otherwise`.
    Result string(Tag record, std::string_view name, std::string_view otherwise, std::string_view* is = nullptr) {
        const Tag t = record.get(name);
        if (is) *is = otherwise;
        if (!t) return kOk;
        if (t.type != nbt::kString) return bad("Not a string:", name);
        if (is) *is = t.str();
        if (t.str() != otherwise) w_.put_string_raw(name, t.str());
        return kOk;
    }
    // Codec.FLOAT; one that is not there stays what it is.
    Result real(Tag record, std::string_view name, bool needed, float& is) {
        const Tag t = record.get(name);
        if (!t && !needed) return kOk;
        if (!t.numeric()) return bad("Not a number:", name);
        is = t.as_float();
        w_.put_float(name, is);
        return kOk;
    }
    // A registry's entry by its name (Registry.byNameCodec), of those that have "minecraft:" before them: its bare name.
    Result type_of(Tag record, std::string& type) {
        const Tag t = record.type == nbt::kCompound ? record.get("type") : Tag{};
        if (t.type != nbt::kString) return bad("There is no", "type");
        type = identifier_of(t.str());
        if (!type.starts_with("minecraft:")) return bad("There is no type", t.str());
        type.erase(0, 10);
        return kOk;
    }
    Result typed(std::string_view type) {  // (last: at the head of this file)
        w_.put_string("type", "minecraft:" + std::string(type));
        return kOk;
    }

    // ---- DialogTypes

    Result dialog_of(Tag t) {
        std::string type;
        if (const Result r = type_of(t, type); r != kOk) return r;
        const bool list = type == "dialog_list", links = type == "server_links", multi = type == "multi_action";
        const bool notice = type == "notice", confirmation = type == "confirmation";
        if (!list && !links && !multi && !notice && !confirmation) return bad("There is no dialog of the type", type);
        if (const Result r = common(t); r != kOk) return r;
        if (notice) {  // optionalFieldOf("action", DEFAULT_ACTION): "OK", which does nothing
            const u32 at = b_.len;
            if (const Tag action = t.get("action")) {
                if (const Result r = button(action, "action"); r != kOk) return r;
                if (is_ok_button(at)) b_.len = at;
            }
        } else if (confirmation) {
            for (const std::string_view name : {"yes", "no"}) {
                const Tag action = t.get(name);
                if (!action) return bad("There is no", name);
                if (const Result r = button(action, name); r != kOk) return r;
            }
        } else {
            if (multi) {
                const Tag actions = t.get("actions");  // nonEmptyList(ActionButton.CODEC.listOf())
                if (!actions.collection() || actions.size() == 0) return bad("Not a list with something in it:", "actions");
                w_.begin_list("actions", nbt::kCompound, actions.size());
                for (const Tag e : actions.elements())
                    if (const Result r = button_of(e); r != kOk) return r;
            }
            if (list)
                if (const Result r = dialogs(t.get("dialogs")); r != kOk) return r;
            if (const Tag exit = t.get("exit_action"))
                if (const Result r = button(exit, "exit_action"); r != kOk) return r;
            if (const Result r = number(t, "columns", 1, kAnyMost, 2); r != kOk) return r;
            if (const Tag columns = t.get("columns"); columns && columns.as_int() > kMostColumns)
                return no(kNotRead, "It has more columns than this server lets a client make");
            if (!multi)
                if (const Result r = number(t, "button_width", 1, kMostWidth, 150); r != kOk) return r;
        }
        return typed(type);
    }

    // CommonDialogData.MAP_CODEC
    Result common(Tag t) {
        bool pause = true;
        Result r = component(t, "title", true);
        if (r == kOk) r = component(t, "external_title", false);
        if (r == kOk) r = flag(t, "can_close_with_escape", true);
        if (r == kOk) r = flag(t, "pause", true, &pause);
        if (r != kOk) return r;
        std::string_view after = "close";  // DialogAction.CODEC: StringRepresentable.fromEnum
        if (const Result a = string(t, "after_action", "close", &after); a != kOk) return a;
        if (after != "close" && after != "none" && after != "wait_for_response") return bad("There is no after_action", after);
        if (const Tag body = t.get("body"))
            if (const Result b = bodies(body); b != kOk) return b;
        if (const Tag inputs = t.get("inputs")) {  // Input.CODEC.listOf(), or none
            if (!inputs.collection()) return bad("Not a list:", "inputs");
            if (inputs.size() != 0) {
                w_.begin_list("inputs", nbt::kCompound, inputs.size());
                for (const Tag e : inputs.elements())
                    if (const Result i = input(e); i != kOk) return i;
            }
        }
        // "data.pause && !data.afterAction.willUnpause()"
        if (pause && after == "none")
            return bad("A dialog that pauses the game has to use an after_action that lets it go on again");
        return kOk;
    }

    // Dialog.LIST_CODEC, a HolderSet: "#" and a tag there is, or some dialogs, of which one stands by itself.
    Result dialogs(Tag t) {
        if (!t) return bad("There is no", "dialogs");
        if (t.type == nbt::kString && t.str().starts_with('#')) {
            const std::string name = identifier_of(t.str().substr(1));
            if (name.empty() || !registry_has_tag("minecraft:dialog", name)) return bad("There is no tag of dialogs", t.str());
            w_.put_string("dialogs", "#" + name);
            return kOk;
        }
        base::ByteBuf each;  // their types and payloads, one after another
        std::vector<u32> begins;
        const auto take = [&](Tag e) {
            begins.push_back(each.len);
            return holder(e, each);
        };
        if (t.collection()) {
            for (const Tag e : t.elements())
                if (const Result r = take(e); r != kOk) return r;
        } else if (const Result r = take(t); r != kOk) {
            return r;
        }
        begins.push_back(each.len);
        const u32 n = static_cast<u32>(begins.size() - 1);
        const auto type = [&](u32 i) { return static_cast<nbt::Type>(each.data[begins[i]]); };
        const auto payload = [&](u32 i) { return std::span<const u8>(each.data + begins[i] + 1, begins[i + 1] - begins[i] - 1); };
        if (n == 1) {
            w_.put_raw("dialogs", type(0), payload(0));
            return kOk;
        }
        nbt::Type of = nbt::kEnd;  // ListTag.write: their one type, or compounds, with what is none wrapped
        for (u32 i = 0; i < n; ++i) of = of == nbt::kEnd || of == type(i) ? type(i) : nbt::kCompound;
        w_.begin_list("dialogs", of, n);
        for (u32 i = 0; i < n; ++i) {
            if (of == type(i)) {
                w_.put_raw(payload(i));
            } else {
                w_.put_raw("", type(i), payload(i));
                w_.end_compound();
            }
        }
        return kOk;
    }

  public:
    // RegistryFileCodec.decode: what reads as an identifier names an element, anything else is one written out.
    Result holder(Tag t, base::ByteBuf& out) {
        nbt::Writer w(out);
        if (t.type == nbt::kString) {
            const std::string id = identifier_of(t.str());
            if (id.empty() || find_dialog(id) < 0) return bad("There is no dialog", t.str());
            w.root(nbt::kString);
            w.put_string(id);
            return kOk;
        }
        w.root(nbt::kCompound);
        Reading in(out, why_);
        const Result r = in.dialog(t);
        w.end_compound();
        return r;
    }

  private:
    // ---- ActionButton

    Result button(Tag t, std::string_view name) {
        w_.begin_compound(name);
        return button_of(t);
    }
    Result button_of(Tag t) {
        if (t.type != nbt::kCompound) return bad("Not a button");
        Result r = component(t, "label", true);
        if (r == kOk) r = component(t, "tooltip", false);
        if (r == kOk) r = number(t, "width", 1, kMostWidth, 150);
        if (r == kOk && t.get("action")) {
            w_.begin_compound("action");
            r = action(t.get("action"));
            w_.end_compound();
        }
        w_.end_compound();
        return r;
    }
    // NoticeDialog.DEFAULT_ACTION: "new ActionButton(new CommonButtonData(CommonComponents.GUI_OK, 150), Optional.empty())". What
    // was written from `at` on is that one, if it is as that one is written.
    bool is_ok_button(u32 at) const {
        base::ByteBuf ok;
        nbt::Writer w(ok);
        w.begin_compound("action");
        w.begin_compound("label");
        w.put_string("translate", "gui.ok");
        w.end_compound();
        w.end_compound();
        return b_.len - at == ok.len && std::equal(ok.data, ok.data + ok.len, b_.data + at);
    }

    // Action.CODEC
    Result action(Tag t) {
        std::string type;
        if (const Result r = type_of(t, type); r != kOk) return r;
        if (type == "dynamic/run_command") {  // CommandTemplate
            const Tag line = t.get("template");
            if (line.type != nbt::kString) return bad("There is no", "template");
            if (const Result r = command_template(line.str()); r != kOk) return r;
            w_.put_string_raw("template", line.str());
        } else if (type == "dynamic/custom") {  // CustomAll
            const Tag id = t.get("id"), additions = t.get("additions");
            const std::string name = id.type == nbt::kString ? identifier_of(id.str()) : std::string();
            if (name.empty()) return bad("Not an identifier:", "id");
            // (One that is longer than a string of a tag, now that its namespace is said, is written as nothing: writeUTF("").)
            w_.put_string("id", name.size() <= nbt::kMaxStringBytes ? std::string_view(name) : std::string_view());
            if (additions) {  // CompoundTag.CODEC: passed on as it is
                if (additions.type != nbt::kCompound) return bad("Not a compound:", "additions");
                w_.entry(nbt::kCompound, "additions");
                nbt::write_map_order(additions, b_);
            }
        } else {
            // StaticAction.WRAPPED_CODECS: a click event's record, of those that a server may send.
            const Result r = text::transcode_click(t, type, b_);
            if (r == kNotRead) return no(r, "It has an action this server does not read, '" + type + "'");
            if (r != kOk) return bad("Not an action that may be:", type);
        }
        return typed(type);
    }

    // StringTemplate.isValidVariableName: letters, digits, '_' - and no name at all is one.
    Result variable(std::string_view name) {
        for (const char c : name) {
            if (static_cast<u8>(c) >= 0x80) return no(kNotRead, "It has a variable whose name this server does not read");
            const bool good = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            if (!good) return bad("Not a name a variable may have:", name);
        }
        return kOk;
    }
    // StringTemplate.fromString: "say $(what)" - there has to be a variable in it.
    Result command_template(std::string_view s) {
        usize start = 0, at = s.find('$');
        while (at != std::string_view::npos) {
            if (at == s.size() - 1 || s[at + 1] != '(') {
                at = s.find('$', at + 1);
                continue;
            }
            const usize end = s.find(')', at + 1);
            if (end == std::string_view::npos) return bad("A variable is not closed in the template", s);
            if (const Result r = variable(s.substr(at + 2, end - at - 2)); r != kOk) return r;
            start = end + 1;
            at = s.find('$', start);
        }
        return start == 0 ? bad("There is no variable in the template", s) : kOk;
    }

    // ---- DialogBody.COMPACT_LIST_CODEC: a list of them, or one by itself - which is how one is written

    Result bodies(Tag t) {
        if (!t.collection()) {
            w_.begin_compound("body");
            return body(t);
        }
        if (t.size() == 0) return kOk;  // (as the default)
        if (t.size() == 1)
            w_.begin_compound("body");
        else
            w_.begin_list("body", nbt::kCompound, t.size());
        for (const Tag e : t.elements())
            if (const Result r = body(e); r != kOk) return r;
        return kOk;
    }
    Result body(Tag t) {
        std::string type;
        Result r = type_of(t, type);
        if (r != kOk) return r;
        if (type == "plain_message") {
            r = message(t);
        } else if (type == "item") {
            r = item_body(t);
        } else {
            return bad("There is no body of the type", type);
        }
        if (r == kOk) r = typed(type);
        w_.end_compound();
        return r;
    }
    // PlainMessage.MAP_CODEC
    Result message(Tag t) {
        const Result r = component(t, "contents", true);
        return r == kOk ? number(t, "width", 1, kMostWidth, 200) : r;
    }
    Result item_body(Tag t) {
        const Tag stack = t.get("item");
        if (!stack) return bad("There is no", "item");
        base::ByteBuf value;
        const Verdict v = template_from_nbt(stack, value);
        if (v == Verdict::kUnsupported) return no(kNotRead, "It has a stack with components this server does not read");
        if (v != Verdict::kOk) return bad("Not a stack:", "item");
        template_to_nbt({value.data, value.len}, w_, "item");
        if (const Tag description = t.get("description")) {
            // PlainMessage.CODEC: the record, or else a text component, which is the contents of one.
            const u32 at = b_.len;
            w_.begin_compound("description");
            Result r = description.type == nbt::kCompound && description.get("contents") ? message(description) : kBad;
            if (r == kBad) {
                std::string* const why = std::exchange(why_, nullptr);  // (what was wrong with the record is what is said)
                b_.len = at;
                w_.begin_compound("description");
                r = component_as(description, "contents");
                why_ = why;
                if (r != kOk) return no(r, "Not a message: 'description'");
                if (why_) why_->clear();
            }
            if (r != kOk) return r;
            w_.end_compound();
        }
        Result r = flag(t, "show_decorations", true);
        if (r == kOk) r = flag(t, "show_tooltip", true);
        if (r == kOk) r = number(t, "width", 1, 256, 16);
        if (r == kOk) r = number(t, "height", 1, 256, 16);
        return r;
    }

    // ---- Input.CODEC: the key, and the control's fields beside it (dispatchMap)

    Result input(Tag t) {
        std::string type;
        if (t.type != nbt::kCompound) return bad("Not an input");
        const Tag key = t.get("key");
        if (key.type != nbt::kString) return bad("There is no", "key");
        Result r = variable(key.str());
        if (r != kOk) return r;
        w_.put_string_raw("key", key.str());
        if (r = type_of(t, type); r != kOk) return r;
        if (type == "boolean") {
            r = component(t, "label", true);
            if (r == kOk) r = flag(t, "initial", false);
            if (r == kOk) r = string(t, "on_true", "true");
            if (r == kOk) r = string(t, "on_false", "false");
        } else if (type == "number_range") {
            r = number_range(t);
        } else if (type == "single_option") {
            r = single_option(t);
        } else if (type == "text") {
            r = text_input(t);
        } else {
            return bad("There is no input of the type", type);
        }
        if (r == kOk) r = typed(type);
        w_.end_compound();
        return r;
    }
    Result number_range(Tag t) {
        float start = 0, end = 0, initial = 0, step = 1;
        Result r = number(t, "width", 1, kMostWidth, 200);
        if (r == kOk) r = component(t, "label", true);
        if (r == kOk) r = string(t, "label_format", "options.generic_value");
        if (r == kOk) r = real(t, "start", true, start);
        if (r == kOk) r = real(t, "end", true, end);
        if (r == kOk) r = real(t, "initial", false, initial);
        if (r == kOk) r = real(t, "step", false, step);
        if (r != kOk) return r;
        if (!(step > 0.0f && step <= FLT_MAX)) return bad("Not a number over nought:", "step");  // POSITIVE_FLOAT
        if (t.get("initial") && (initial < std::min(start, end) || initial > std::max(start, end)))
            return bad("Not between start and end:", "initial");
        return kOk;
    }
    Result single_option(Tag t) {
        if (const Result r = number(t, "width", 1, kMostWidth, 200); r != kOk) return r;
        const Tag options = t.get("options");  // nonEmptyList(SingleOptionInput.Entry.CODEC.listOf())
        if (!options.collection() || options.size() == 0) return bad("Not a list with something in it:", "options");
        u32 chosen = 0;
        w_.begin_list("options", nbt::kCompound, options.size());
        for (const Tag e : options.elements()) {
            if (e.type == nbt::kString) {  // ("withAlternative(FULL_CODEC, Codec.STRING, ...)": its id alone)
                w_.put_string_raw("id", e.str());
            } else {
                if (e.type != nbt::kCompound || e.get("id").type != nbt::kString) return bad("Not an option:", "options");
                w_.put_string_raw("id", e.get("id").str());
                bool initial = false;
                Result r = component(e, "display", false);
                if (r == kOk) r = flag(e, "initial", false, &initial);
                if (r != kOk) return r;
                chosen += initial;
            }
            w_.end_compound();
        }
        Result r = component(t, "label", true);
        if (r == kOk) r = flag(t, "label_visible", true);
        return r != kOk ? r : chosen > 1 ? bad("More than one option is the initial one") : kOk;
    }
    Result text_input(Tag t) {
        std::string_view initial;
        Result r = number(t, "width", 1, kMostWidth, 200);
        if (r == kOk) r = component(t, "label", true);
        if (r == kOk) r = flag(t, "label_visible", true);
        if (r == kOk) r = string(t, "initial", "", &initial);
        if (r == kOk) r = number(t, "max_length", 1, kAnyMost, 32);
        if (r != kOk) return r;
        if (const Tag lines = t.get("multiline")) {  // MultilineOptions.CODEC: both may be left out, and are then not said
            if (lines.type != nbt::kCompound) return bad("Not a compound:", "multiline");
            w_.begin_compound("multiline");
            r = number(lines, "max_lines", 1, kAnyMost, 0);
            if (r == kOk) r = number(lines, "height", 1, 512, 0);
            if (r != kOk) return r;
            w_.end_compound();
        }
        const Tag most = t.get("max_length");
        // "o.initial.length() <= o.maxLength()"
        if (nbt::utf16_length(initial) > static_cast<u32>(most ? most.as_int() : 32))
            return bad("Longer than max_length:", "initial");
        return kOk;
    }

    base::ByteBuf& b_;
    nbt::Writer w_;
    std::string* why_;
};

}  // namespace

text::Result inline_dialog_from_nbt(Tag tag, base::ByteBuf& out, std::string* why) {
    if (why) why->clear();
    // (Strings are compared and copied as bytes: as text::transcode has it.)
    if (!tag.doc || !tag.doc->plain_strings()) {
        if (why) *why = "It has a string this server does not read";
        return kNotRead;
    }
    base::ByteBuf plain;
    nbt::Writer w(plain);
    w.root(nbt::kCompound);
    if (const Result r = Reading(plain, why).dialog(tag); r != kOk) return r;
    w.end_compound();
    nbt::Doc doc;
    if (doc.parse({plain.data, plain.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        if (why) *why = "It is nested deeper than this server reads";
        return kNotRead;
    }
    nbt::Writer(out).root(nbt::kCompound);
    nbt::write_map_order(doc.root(), out);
    return kOk;
}

text::Result dialog_from_nbt(Tag tag, base::ByteBuf& out) {
    if (tag.type != nbt::kString) return inline_dialog_from_nbt(tag, out);
    return Reading(out, nullptr).holder(tag, out);
}

}  // namespace item
