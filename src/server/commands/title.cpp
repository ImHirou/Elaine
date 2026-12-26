// SPDX-License-Identifier: GPL-3.0-or-later
// /title (TitleCommand): the line in the middle of a client's screen, the one under it and the one over its hotbar, for how long
// they are there, and that they are there no more. A server keeps nothing of any of it.
#include <memory>

#include "server/commands/shown.hpp"
#include "server/records/scores.hpp"
#include "text/component.hpp"

namespace server {

using namespace proto;
using text::Text;

Game::Shown::Deed Game::Shown::title(cmd::Invocation& in) {
    Game& g = in.game;
    const auto frame = std::make_shared<base::ByteBuf>();  // (of what is the same for all of them)
    Deed deed;
    const auto said = [&deed](std::string_view key) {
        const std::string k = "commands.title." + std::string(key);
        deed.single = [k](Text name) { return Text::translatable(k + ".single").arg(std::move(name)); };
        deed.multiple = [k](u32 all) { return Text::translatable(k + ".multiple").arg(all); };
    };
    const std::string_view what = in.steps[2].name;
    if (what == "clear" || what == "reset") {
        const bool reset = what == "reset";
        said(reset ? "reset" : "cleared");
        deed.each = [&g, frame, reset](u32 pi) {
            return send_same(g, pi, cb::ClearTitles{reset}, *frame) ? Did::kIt : Did::kNothing;
        };
        return deed;
    }
    if (what == "times") {
        said("times");
        const cb::SetTitlesAnimation times{in.integer("fadeIn"), in.integer("stay"), in.integer("fadeOut")};
        deed.each = [&g, frame, times](u32 pi) { return send_same(g, pi, times, *frame) ? Did::kIt : Did::kNothing; };
        return deed;
    }
    said(what == "title" ? "show.title" : what == "subtitle" ? "show.subtitle" : "show.actionbar");
    // showTitle: "ComponentUtils.resolve(ResolutionContext.builder().withSource(source).withEntityOverride(player).build(),
    // title)", for each of them: one that asks for nothing is the same for all.
    const std::vector<u8>& written = in.value("title")->tag;
    const bool own = text::holds_score(written);
    deed.each = [&g, &in, frame, &written, own, what](u32 pi) {
        std::vector<u8> resolved;
        if (UNLIKELY(own)) {
            if (!Scores::resolved(in, "title", resolved, pi)) return Did::kFailed;
            frame->clear();
        }
        const std::span<const u8> text = own ? resolved : written;
        const bool sent = what == "title"      ? send_same(g, pi, cb::SetTitleText{text}, *frame)
                          : what == "subtitle" ? send_same(g, pi, cb::SetSubtitleText{text}, *frame)
                                               : send_same(g, pi, cb::SetActionBarText{text}, *frame);
        if (sent) return Did::kIt;
        in.fail(Text::literal("That text is too large to send"));
        return Did::kFailed;
    };
    return deed;
}

}  // namespace server
