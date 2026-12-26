// SPDX-License-Identifier: GPL-3.0-or-later
// What a command puts on a client's screen: /title, /posteffect, /dialog, /particle (server/commands/title.cpp, posteffect.cpp,
// dialog.cpp, particle.cpp).
//
// Three of them do something to one player after another and say of how many (CommandResponseTracker): a Deed is what such a line
// does to each and what is said of it, and Game::Commands::show carries it out on those of its targets that are here.
#pragma once

#include <functional>
#include <span>
#include <string_view>

#include "server/game.hpp"
#include "text/text.hpp"

namespace server {

struct Game::Shown {
    enum class Did : u8 {
        kIt,       // it is counted
        kNothing,  // it is not: nothing changed (CommandResponseTracker's NON_ZERO)
        kFailed,   // the line ends here, and has said why
    };
    struct Deed {
        std::function<Did(u32 pi)> each;
        std::function<text::Text(text::Text name)> single;  // of the one it was done to
        std::function<text::Text(u32 all)> multiple;        // ...of so many, or of none where `failed` says nothing
        std::string_view failed = {};                       // what is said where it was done to nobody
    };
    // What `in` is to do, a line of that command.
    static Deed title(cmd::Invocation& in);
    static Deed post_effect(cmd::Invocation& in);  // ...add, clear, remove
    static Deed dialog(cmd::Invocation& in);

    static i32 post_effects(cmd::Invocation& in, u32 pi);  // /posteffect list
    // ParticleCommand.sendParticles: to those of `viewers` - rows - that are near enough.
    static i32 particle(cmd::Invocation& in, const double at[3], const double delta[3], std::span<const u32> viewers);

    // ServerPlayer.openDialog, of what a click event has: a dialog's name or the whole of it, as text::transcode wrote it.
    static void open_dialog(Game& g, u32 pi, nbt::Tag dialog);

    // What several are sent is encoded once: `frame` holds it from the first on. False: no frame holds it.
    template <class Packet>
    static bool send_same(Game& g, u32 pi, const Packet& packet, base::ByteBuf& frame) {
        if (frame.len == 0 && !proto::try_write_packet(frame, g.s_.compression_threshold, packet)) return false;
        g.out(pi).append(frame.data, frame.len);
        return true;
    }
};

}  // namespace server
