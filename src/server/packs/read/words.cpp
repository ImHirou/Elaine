// SPDX-License-Identifier: GPL-3.0-or-later
// How what is said reads: `chat_type/*.json` (ChatType.DIRECT_CODEC), of which a client decorates what it is sent and the server
// what it tells its log and whoever is no player; and `dialog/*.json` (Dialog.DIRECT_CODEC), which the server has by their
// numbers and a client shows.
#include <yyjson.h>

#include <algorithm>
#include <vector>

#include "item/dialog.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/json.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "text/component.hpp"

#include PROTO_GEN_CHAT_TYPES_HPP

namespace server::packs {

namespace {

namespace chat = proto::gen::chat_type;

// ChatTypeDecoration.CODEC. The words it names are in `key` and `style`, which the row does not hold.
chat::Decoration decoration(Record& of, std::string& key, std::string& style) {
    constexpr std::string_view kParams[] = {"sender", "target", "content"};  // ChatTypeDecoration.Parameter
    static_assert(chat::kSender == 0 && chat::kTarget == 1 && chat::kContent == 2);
    chat::Decoration out{};
    key = of.text("translation_key");
    for (const Record::Both& one : of.elements("parameters")) {
        const std::string_view name = yyjson_is_str(one.json) ? text_of(one.json) : std::string_view();
        const auto at = std::ranges::find(kParams, name);
        if (at == std::end(kParams)) return of.no("Unknown element name: " + std::string(name) + " (parameters)"), out;
        // (Whatever says more of them than a translation has places for is a client's to show.)
        if (out.count < chat::kMostParams) out.params[out.count++] = static_cast<chat::Param>(at - std::begin(kParams));
    }
    if (of.has("style")) {  // Style.Serializer.CODEC; Style.EMPTY
        base::ByteBuf made;
        if (const nbt::Tag said = of.look("style").tag; !said || text::transcode_style(said, made) != text::Result::kOk)
            return of.no("Not a style, or one that this server does not read"), out;
        if (made.len <= 2) made.clear();  // (an empty compound is Style.EMPTY, as if there were none)
        of.say("style", {made.data, made.len});
        style.assign(reinterpret_cast<const char*>(made.data), made.len);
    }
    return out;
}

}  // namespace

void read_chat_types(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "chat_type";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& types = r.numbers.of(kFolder);
    std::vector<chat::Decoration> rows =
        r.rows<chat::Decoration>(kFolder, chat::jar::kChat, chat::jar::kChat[proto::reg::chat_type::kChat]);
    std::vector<std::string> words(rows.size() * 2);  // of each its key and its style: the rows look into them
    std::vector<bool> made(rows.size());
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record type(r, e, why);
        const u32 number = types.find(e.id);
        chat::Decoration row{};
        type.within("chat", [&](Record& its) { row = decoration(its, words[number * 2], words[number * 2 + 1]); });
        std::string key, style;
        type.within("narration", [&](Record& its) { decoration(its, key, style); });  // (what a client reads aloud)
        if (!type.good()) return false;
        rows[number] = row, made[number] = true;
        return true;
    });
    const std::span<const std::string> kept = out.rows.hold(std::move(words));
    for (u32 i = 0; i < rows.size(); ++i)
        if (made[i]) rows[i].translation_key = kept[i * 2], rows[i].style = kept[i * 2 + 1];
    out.rows.take(chat::kChat, std::move(rows));
}

void read_dialogs(const Reading& r, Once&) {
    if (!r.wants("dialog")) return;
    base::ByteBuf made;
    r.each("dialog", [&](const Element& e, std::string& why) {
        made.clear();
        if (item::inline_dialog_from_nbt(e.tag, made, &why) == text::Result::kOk) return e.says({made.data, made.len}), true;
        if (why.empty()) why = "Not a dialog, or one that this server does not read";
        return false;
    });
}

}  // namespace server::packs
