// SPDX-License-Identifier: GPL-3.0-or-later
// Dialogs: a screen that the server describes and a client shows - a title, a text or a stack here and there, what may be
// filled in, and buttons that do something (net.minecraft.server.dialog).
//
// A dialog is an element of a registry that every client has (minecraft:dialog: three, two of which list the dialogs of a tag),
// or one that is written out: a tag that Dialog.DIRECT_CODEC reads, which is how it travels too. What is here is that codec both
// ways at once, as text::transcode is a text component's: it reads a tag as vanilla does - each type of dialog, of body, of
// input, of action, their ranges and their defaults - and appends the tag vanilla writes for what it read, byte for byte, the
// order of its HashMaps included. So nothing that somebody spelled reaches a client.
//
//   notice, confirmation, multi_action, dialog_list, server_links      DialogTypes
//   plain_message, item                                                DialogBodyTypes
//   boolean, number_range, single_option, text                         InputControlTypes
//   open_url, run_command, suggest_command, show_dialog, change_page,  ActionTypes: a click event's (text::transcode_click), and
//   copy_to_clipboard, custom, dynamic/run_command, dynamic/custom     two that a client puts together out of what was filled in
//
// Not read, and answered kUnsupported: what a text component or a stack in it has that they do not read; a variable whose name
// has other letters than a to z (Character.isLetterOrDigit knows those of every script); one nested in others deeper than
// kMostNested; one of more columns than a client can be trusted with (kMostColumns).
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"
#include "text/component.hpp"

namespace item {

inline constexpr u32 kMostNested = 16;  // a dialog in a dialog in a dialog

// The names of the registry, in the order of their ids.
std::span<const std::string_view> dialog_names();
// ...and the id of one, in full; -1: there is none.
i32 find_dialog(std::string_view id);

// Dialog.CODEC, a Holder<Dialog>: the name of an element of the registry, or a dialog written out. For kOk what vanilla writes
// is appended, type and payload: a string or a compound. (It is what text::set_dialogs is given.)
text::Result dialog_from_nbt(nbt::Tag tag, base::ByteBuf& out);
// Dialog.DIRECT_CODEC: one written out. `why`: what of it is wrong, in words of our own, where it is not kOk.
text::Result inline_dialog_from_nbt(nbt::Tag tag, base::ByteBuf& out, std::string* why = nullptr);

}  // namespace item
