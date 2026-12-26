// SPDX-License-Identifier: GPL-3.0-or-later
// /particle (ParticleCommand): some particles about a place, shown to whoever is near it in the level of the line - or to those
// of the players that are named who are.
#include "server/commands/shown.hpp"
#include "server/save/particle_tags.hpp"

namespace server {

using namespace proto;
using text::Text;

i32 Game::Shown::particle(cmd::Invocation& in, const double at[3], const double delta[3], std::span<const u32> viewers) {
    Game& g = in.game;
    const cmd::Value& name = *in.value("name");
    const bool force = in.has("force");
    const float speed = static_cast<float>(in.number("speed"));
    // "new ClientboundLevelParticlesPacket(particle, overrideLimiter, alwaysShow, x, y, z, (float) xDist, ..., (float) speed,
    // count)": the first is `force`, the second false.
    cb::LevelParticles packet{static_cast<u32>(name.integer),
                              force,
                              false,
                              at[0],
                              at[1],
                              at[2],
                              static_cast<float>(delta[0]),
                              static_cast<float>(delta[1]),
                              static_cast<float>(delta[2]),
                              speed,
                              speed,
                              speed,
                              in.integer("count")};
    packet.made = name.tag;
    // ServerLevel.sendParticles: "player.level() == this" - the line is run in that level's game -, and
    // "player.blockPosition().closerToCenterThan(new Vec3(x, y, z), overrideLimiter ? 512.0 : 32.0)".
    const double most = force ? 512.0 : 32.0;
    base::ByteBuf frame;
    i32 told = 0;
    for (const u32 pi : viewers) {
        const double dx = static_cast<double>(floor_int(g.ents_.x[pi])) + 0.5 - at[0];
        const double dy = static_cast<double>(floor_int(g.ents_.y[pi])) + 0.5 - at[1];
        const double dz = static_cast<double>(floor_int(g.ents_.z[pi])) + 0.5 - at[2];
        if (!(dx * dx + dy * dy + dz * dz < most * most)) continue;
        if (!send_same(g, pi, packet, frame)) return in.fail(Text::literal("That particle is too large to send"));
        ++told;
    }
    if (told == 0) return in.fail(Text::translatable("commands.particle.failed"));
    in.success(Text::translatable("commands.particle.success").arg(particle_names()[static_cast<u32>(name.integer)]));
    return told;
}

}  // namespace server
