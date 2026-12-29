// SPDX-License-Identifier: GPL-3.0-or-later
// Text components: vanilla's Component - the styled text of an item's name and lore, of signs
// and books, of everything a player reads.
//
// A component travels as an NBT tag and is read by a codec (ComponentSerialization.CODEC), not
// by a layout: one text has many spellings - "hi", {text:"hi"}, ["hi"], {type:"text",text:"hi"},
// with keys in any order and unknown ones ignored - and vanilla, having decoded any of them
// into the same object, writes one. transcode() is that round trip without the object: it
// reads a tag as the codec does and appends the tag the codec writes, byte for byte what a
// vanilla server sends for it (compound entries in the order of its HashMap included). So
// equal texts become equal bytes, and nothing a client spelled reaches another client.
//
// Read: plain text, translatable (with fallback and arguments), keybind, score, selector, nbt, object (a sprite of an atlas, a
// player's head - whose profile the item layer reads, as it does an item's `profile`); children ("extra");
// the whole style - colour (named or #RRGGBB), shadow colour, bold, italic, underlined,
// strikethrough, obfuscated, insertion, font - with click events open_url, run_command,
// suggest_command, change_page, copy_to_clipboard, custom and show_dialog (its dialog through the item
// layer: set_dialogs), and the hover events show_text, show_entity and show_item (its stack's components
// through the item layer too: set_item_components).
// Not read, and answered kUnsupported: a show_item whose stack has a component the item layer does not read; a
// show_entity whose UUID is spelled otherwise than UUID.toString spells it, and may be one all the same; a URL
// of http or https that is not plainly one (Java's URI parser decides those).
#pragma once

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"

namespace text {

enum class Result : u8 {
    kOk,
    kUnsupported,  // may well be a component to vanilla, but holds something this server does not read
    kInvalid,      // the codec answers with an error: vanilla throws
};

// Reads the component `tag` describes and, for kOk, appends the tag vanilla writes for it:
// type byte and payload, without a name. Otherwise `out` holds rubbish past its old length.
// The scratch space is the thread's own (thread_local); a show_item's components are read as a
// patch of the thread's store (item::patches()), so a thread with one only.
//
// `partial`: for a tag that the world has kept (item/codec.hpp: value_from_nbt), of which vanilla goes on with what could be
// read. A child and an argument that are none are not there, nor is a field of the style or of what is under the mouse that a
// record may do without. What says what the text is has to be right - and all that lies in it, where only its fields say of which
// type it is (ComponentSerialization.FuzzyCodec takes no type of which something was wrong). (A dialog of a click with a mistake
// in it is none here.)
Result transcode(nbt::Tag tag, base::ByteBuf& out, bool partial = false);

// The fields of a click event by themselves, its action said beside them ("run_command"), as entries of the compound
// that is open: what an action of a dialog has (StaticAction), whose `type` is the action's name.
Result transcode_click(nbt::Tag tag, std::string_view action, base::ByteBuf& out);

// The same of a style by itself (Style.Serializer.CODEC): a compound of its fields, which may be none.
Result transcode_style(nbt::Tag tag, base::ByteBuf& out);

// What among a component's contents is for the server to fill in: a client shows nothing for it. A score (ScoreContents), whom a
// selector names (SelectorContents), and what an entity, a block or a storage has at a path (NbtContents).
struct Hole {
    enum Kind : u8 { kScore, kSelector, kData } kind = kScore;
    enum Source : u8 { kEntity, kBlock, kStorage } source = kEntity;  // kData: whose
    bool interpret = false, plain = false;                            // ...
    std::string of;         // as they are written: a score's holder - a name, "*", a selector -, a selector, a path
    std::string objective;  // kScore
    std::string where;      // kData: a selector, a place ("~ ~1 ~"), an identifier
    // What stands between two of what there is of it: a component's tag, resolved. Empty: it does not say.
    std::vector<u8> separator;
};
// What stands for one is said by whoever knows: a component's tag (type, payload), appended.
using Fill = std::function<void(const Hole& hole, base::ByteBuf& out)>;
// ComponentUtils.resolve: transcode() with something else in the places of those - in its children, its arguments and the text
// it shows under the mouse too, each with the style laid over it that was the hole's.
Result resolve(nbt::Tag tag, const Fill& fill, base::ByteBuf& out);
// Whether a component, as transcode wrote it, may hold one: what holds none needs no resolving.
bool needs_resolving(std::span<const u8> component);
inline bool holds_score(std::span<const u8> component) { return needs_resolving(component); }

// A selector, a path and a place in a component are strings that are read as a command's argument is (CompilableString): one that
// is none makes it no component. Who reads those sits above this one, and hands it over; until it has, such a component is
// kUnsupported.
struct Compilers {
    bool (*selector)(std::string_view) = nullptr;
    bool (*path)(std::string_view) = nullptr;
    bool (*position)(std::string_view) = nullptr;
};
void set_compilers(const Compilers& all);

// The components of the stack a hover event shows (show_item) are read by the item layer, which
// sits above this one: it hands over what reads `components` as DataComponentPatch.CODEC does
// and appends the payload of the compound vanilla writes for them (`partial`: transcode's). Until it has, such a stack
// is kUnsupported.
using ItemComponents = Result (*)(nbt::Tag components, base::ByteBuf& out, bool partial);
void set_item_components(ItemComponents codec);
// Likewise a dialog that a click opens (show_dialog): it reads one - by its name, or written out - as Dialog.CODEC does, and
// appends the tag vanilla writes for it, its type first (item/dialog.hpp).
using Dialogs = Result (*)(nbt::Tag dialog, base::ByteBuf& out);
void set_dialogs(Dialogs codec);

}  // namespace text
