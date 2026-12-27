// SPDX-License-Identifier: GPL-3.0-or-later
// Text components: JSON in a string until 1.21.5, a tag since.
#include <algorithm>
#include <charconv>

#include "nbt/upgrade/json.hpp"
#include "nbt/upgrade/steps.hpp"
#include "nbt/upgrade/uri.hpp"

namespace nbt::upgrade {

// UnflattenTextComponentFix.unflattenJson. What it makes is read by the new schema: the names and the stacks a hover event has in
// it become what reading makes of them (Walk::reading; upgrade.cpp reads what this step made).
void unflatten_text_component(Tree& t, const Step&, Said& said) {
    if (!is_text(&t)) return;
    Json json = parse_json(t.str());
    if (json.as_tag)
        t = std::move(json.tag);
    else if (!json.null)  // (an empty string is a null to Gson, and stays an empty string)
        said.add(Said::Kind::kText, t.str());
}

void legacy_hover_event(Tree& t, const Step&, Said&) {
    Tree* const hover = get(t, "hoverEvent");
    if (!hover || !get(*hover, "value")) return;
    if (text_or(get(*hover, "action")) == "show_text") return rename(*hover, "value", "contents");
    // createPlaceholderHover: what an item or an entity had said of itself in a string is shown as that.
    Tree contents = map(), to = map();
    set(contents, "text", text("Legacy hoverEvent: " + stable_json(*hover)));
    set(to, "action", text("show_text"));
    set(to, "contents", std::move(contents));
    *hover = std::move(to);
}

void text_component_stringified_flags(Tree& t, const Step&, Said&) {
    for (const sv name : {"bold", "italic", "underlined", "strikethrough", "obfuscated"})
        if (Tree* const flag = get(t, name); is_text(flag)) {
            // Boolean.parseBoolean: "true", in letters of either case
            const sv s = flag->str();
            const bool is = s.size() == 4 && std::ranges::equal(s, sv("true"), {}, [](char c) {
                                return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
                            });
            *flag = of_bool(is);
        }
}

namespace {

// validateChat: no section sign, no control character.
bool valid_chat(sv s) {
    for (usize i = 0; i < s.size(); ++i) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x20 || c == 0x7F || (c == 0xC2 && i + 1 < s.size() && static_cast<u8>(s[i + 1]) == 0xA7)) return false;
        if (c == 0xC0) return false;  // (nought, as a tag has it)
    }
    return true;
}

// ("copyFields(dynamic.remove("contents"), contents, ...)": what stood under those names before is laid over.)
void lift(Tree& t, std::initializer_list<sv> names) {
    Tree contents = take(t, "contents");
    for (const sv name : names) set(t, name, take(contents, name));
}

void fix_hover_event(Tree& hover) {
    const std::string action(text_or(get(hover, "action")));
    if (action == "show_text") {
        rename(hover, "contents", "value");
    } else if (action == "show_item") {
        lift(hover, {"id", "count", "components"});
    } else if (action == "show_entity") {
        lift(hover, {"id", "type", "name"});
        rename(hover, "id", "uuid");
        rename(hover, "type", "id");
    }
}

void fix_click_event(Tree& click) {
    const std::string action(text_or(get(click, "action")));
    const sv value = text_or(get(click, "value"));
    if (action == "open_url") {
        if (!valid_uri(value)) return void(click = Tree());
        rename(click, "value", "url");
    } else if (action == "open_file") {
        rename(click, "value", "path");
    } else if (action == "run_command" || action == "suggest_command") {
        if (!valid_chat(value)) return void(click = Tree());
        rename(click, "value", "command");
    } else if (action == "change_page") {
        const Tree page = take(click, "value");
        i32 n = int_or(&page, 0);
        if (!is_number(&page)) {  // Integer.parseInt
            sv s = text_or(&page);
            if (s.starts_with('+') && s.size() > 1 && s[1] != '-') s.remove_prefix(1);
            const auto [to, err] = std::from_chars(s.data(), s.data() + s.size(), n);
            if (s.empty() || err != std::errc() || to != s.data() + s.size()) return void(click = Tree());
        }
        set(click, "page", of_int(std::max(n, 1)));
    }
}

}  // namespace

void text_component_hover_and_click_event(Tree& t, const Step&, Said&) {
    // ("hasHover || hasClick": a hover event whose action V4290 does not know is none, and a text with no other is left
    // untouched. The game reads no hoverEvent any more; made a hover_event, it would cost the text itself.)
    const Tree* const hover = get(t, "hoverEvent");
    const sv action = hover ? text_or(get(*hover, "action")) : sv();
    if (action != "show_text" && action != "show_item" && action != "show_entity" && !get(t, "clickEvent")) return;
    rename(t, "hoverEvent", "hover_event", fix_hover_event);
    rename(t, "clickEvent", "click_event", fix_click_event);
}

}  // namespace nbt::upgrade
