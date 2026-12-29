// SPDX-License-Identifier: GPL-3.0-or-later
// Packet layouts for the protocol in proto/gen/current.hpp (Minecraft 26.4.1, protocol 779).
//
// Every layout here was read off the vanilla jar's StreamCodec (see the mc-reference skill);
// the field comments name anything that differs from 1.21.x. Clientbound packets are structs
// with  kId / bound() / encode();  serverbound ones are structs with a static decode(Reader&).
// Keep this file layout-only: no game logic, no allocation in encode/decode.
#pragma once

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include "proto/sounds.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace proto {

namespace entity_type = gen::entity_type;
namespace entity_data = gen::entity_data;
namespace pose = gen::pose;
namespace swing_animation = gen::swing_animation;

// SwingAnimation: how an arm swings (SwingAnimationType) and for how many ticks. Default-made
// it is SwingAnimation.DEFAULT, a whack of 6 ticks. (An item's is short; `/swing` names any
// number of ticks up to Integer.MAX_VALUE, a VarInt on the wire.)
struct Swing {
    u8 type = swing_animation::kDefaultType;
    u32 ticks = swing_animation::kDefaultTicks;
    bool operator==(const Swing&) const = default;
};

struct ProfileProperty {
    std::string_view name;
    std::string_view value;
    std::string_view signature;  // empty = unsigned
};

inline usize profile_props_bound(std::span<const ProfileProperty> props) {
    usize n = kVarIntMaxBytes;
    for (const auto& p : props) n += str_bound(p.name) + str_bound(p.value) + 1 + str_bound(p.signature);
    return n;
}
inline u8* put_profile_props(u8* p, std::span<const ProfileProperty> props) {
    p = put_varint(p, static_cast<u32>(props.size()));
    for (const auto& pr : props) {
        p = put_str(p, pr.name);
        p = put_str(p, pr.value);
        p = put_bool(p, !pr.signature.empty());
        if (!pr.signature.empty()) p = put_str(p, pr.signature);
    }
    return p;
}

// A game profile exactly as ByteBufCodecs.GAME_PROFILE writes it: uuid, name, properties.
// It never changes while a player is online, so it is encoded once at join and reused.
inline usize profile_wire_bound(std::string_view name, std::span<const ProfileProperty> props) {
    return 16 + str_bound(name) + profile_props_bound(props);
}
inline u8* put_profile_wire(u8* p, Uuid uuid, std::string_view name, std::span<const ProfileProperty> props) {
    p = put_uuid(p, uuid);
    p = put_str(p, name);
    return put_profile_props(p, props);
}

// An item stack as ItemStack.OPTIONAL_STREAM_CODEC writes it for a client: the count, and for a
// count above zero the item id and the component patch (DataComponentPatch.STREAM_CODEC: both
// entry counts, the added components each as type + value, the removed types). `patch` is those
// bytes, ready-made (item::Patches keeps them); empty means "no components", two zero counts.
struct ItemView {
    u32 count = 0;
    u32 item = 0;
    std::span<const u8> patch;
};
inline usize item_bound(const ItemView& s) {
    return s.count ? varint_size(s.count) + varint_size(s.item) + std::max<usize>(s.patch.size(), 2) : 1;
}
ALWAYS_INLINE u8* put_item(u8* p, const ItemView& s) {
    if (!s.count) return put_u8(p, 0);
    p = put_varint(put_varint(p, s.count), s.item);
    if (s.patch.empty()) return put_be16(p, 0);
    return put_bytes(p, s.patch.data(), s.patch.size());
}

// ============================================================================ clientbound
namespace cb {

// ---------------------------------------------------------------- status
struct StatusResponse {
    static constexpr u32 kId = ids::status::cb::kStatusResponse;
    std::string_view json;
    usize bound() const { return str_bound(json); }
    u8* encode(u8* p) const { return put_str(p, json); }
};
struct StatusPong {
    static constexpr u32 kId = ids::status::cb::kPongResponse;
    u64 time;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_be64(p, time); }
};

// ---------------------------------------------------------------- login
struct LoginDisconnect {  // reason is a JSON text component here (NBT everywhere else)
    static constexpr u32 kId = ids::login::cb::kLoginDisconnect;
    std::string_view json;
    usize bound() const { return str_bound(json); }
    u8* encode(u8* p) const { return put_str(p, json); }
};
// ClientboundKeyPacket: what the client needs to make the session's keys (crypto/session_keys.hpp), and whether it is to tell
// Mojang.
struct LoginKey {
    static constexpr u32 kId = ids::login::cb::kKey;
    u64 salt;
    std::string_view server_name;    // "serverId": 20 letters at the most
    std::span<const u8> public_key;  // X.509 SubjectPublicKeyInfo, of X25519 (ByteBufCodecs.X509_XDH_PUBLIC_KEY)
    bool should_authenticate;
    usize bound() const { return 8 + str_bound(server_name) + kVarIntMaxBytes + public_key.size() + 1; }
    u8* encode(u8* p) const {
        p = put_be64(p, salt);
        p = put_str(p, server_name);
        p = put_varint(p, static_cast<u32>(public_key.size()));
        p = put_bytes(p, public_key.data(), public_key.size());
        return put_bool(p, should_authenticate);
    }
};
// From which size on a packet will be deflated; that it is from now on, LoginFinished says.
struct SetupCompression {
    static constexpr u32 kId = ids::login::cb::kSetupCompression;
    i32 threshold;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, static_cast<u32>(threshold)); }
};
// ConnectionOptionsPacket's bits: what its receiver switches on over this packet - for what it reads, behind the packet; for what
// it writes, behind its answer to it. (ClientHandshakePacketListenerImpl.applyConnectionOptions)
namespace connection_option {
inline constexpr u8 kEncryption = 1, kCompression = 2;
}
struct ApplyOptions {  // its answer is `options_applied`
    static constexpr u32 kId = ids::login::cb::kApplyOptions;
    u8 options;
    usize bound() const { return 1; }
    u8* encode(u8* p) const { return put_u8(p, options); }
};
struct LoginFinished {
    static constexpr u32 kId = ids::login::cb::kLoginFinished;
    Uuid uuid;
    std::string_view name;
    std::span<const ProfileProperty> props;
    Uuid session_id;  // 26.x: per-server-run id appended after the profile
    u8 options;       // connection_option: its answer is `login_acknowledged`
    usize bound() const { return 16 + str_bound(name) + profile_props_bound(props) + 16 + 1; }
    u8* encode(u8* p) const {
        p = put_uuid(p, uuid);
        p = put_str(p, name);
        p = put_profile_props(p, props);
        p = put_uuid(p, session_id);
        return put_u8(p, options);
    }
};

// ClientboundCustomQueryPacket: the question's number, a channel, and whatever is asked there. (No client knows a channel:
// ClientHandshakePacketListenerImpl.handleCustomQuery answers with nothing. A proxy knows its own.)
struct CustomQuery {
    static constexpr u32 kId = ids::login::cb::kCustomQuery;
    u32 question;
    std::string_view channel;
    std::span<const u8> data;
    usize bound() const { return kVarIntMaxBytes + str_bound(channel) + data.size(); }
    u8* encode(u8* p) const {
        p = put_varint(p, question);
        p = put_str(p, channel);
        return put_bytes(p, data.data(), data.size());
    }
};

// ---------------------------------------------------------------- configuration
struct ConfigBrand {  // custom_payload minecraft:brand
    static constexpr u32 kId = ids::configuration::cb::kCustomPayload;
    std::string_view brand;
    usize bound() const { return 32 + str_bound(brand); }
    u8* encode(u8* p) const {
        p = put_str(p, "minecraft:brand");
        return put_str(p, brand);
    }
};
struct ConfigDisconnect {
    static constexpr u32 kId = ids::configuration::cb::kDisconnect;
    std::string_view text;
    usize bound() const { return nbt_text_bound(text); }
    u8* encode(u8* p) const { return put_nbt_text(p, text); }
};
struct ConfigDisconnectComponent {
    static constexpr u32 kId = ids::configuration::cb::kDisconnect;
    std::span<const u8> component;
    usize bound() const { return component.size(); }
    u8* encode(u8* p) const { return put_bytes(p, component.data(), component.size()); }
};
struct ConfigKeepAlive {
    static constexpr u32 kId = ids::configuration::cb::kKeepAlive;
    u64 id;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_be64(p, id); }
};
struct EnabledFeatures {
    static constexpr u32 kId = ids::configuration::cb::kUpdateEnabledFeatures;
    std::span<const std::string> more;  // beside "minecraft:vanilla": what the world was made with
    usize bound() const {
        usize n = 32;
        for (const std::string& flag : more) n += str_bound(flag);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, 1 + static_cast<u32>(more.size()));
        p = put_str(p, "minecraft:vanilla");
        for (const std::string& flag : more) p = put_str(p, flag);
        return p;
    }
};
// We only ever offer the vanilla core pack of our own version. (Vanilla names a pack that holds a feature as well, for what of it
// need not be told whole. That of trade_rebalance has nothing that a client is told of.)
struct SelectKnownPacks {
    static constexpr u32 kId = ids::configuration::cb::kSelectKnownPacks;
    usize bound() const { return 64; }
    u8* encode(u8* p) const {
        p = put_varint(p, 1);
        p = put_str(p, "minecraft");
        p = put_str(p, "core");
        return put_str(p, gen::kVersionName);
    }
};
struct FinishConfiguration {
    static constexpr u32 kId = ids::configuration::cb::kFinishConfiguration;
    usize bound() const { return 0; }
    u8* encode(u8* p) const { return p; }
};

// ---------------------------------------------------------------- play
struct Login {
    static constexpr u32 kId = ids::play::cb::kLogin;
    i32 entity_id;
    bool hardcore;
    std::span<const std::string_view> dimensions;
    u32 max_players;
    u32 view_distance;
    u32 simulation_distance;
    bool reduced_debug_info;
    bool show_death_screen;
    bool limited_crafting;
    // CommonPlayerSpawnInfo. (26.4: no hashed seed and no "is debug" in it.)
    u32 dimension_type;  // id in the dimension_type registry
    std::string_view dimension;
    u8 game_mode;           // 26.x: VarInt (was a byte)
    i8 previous_game_mode;  // -1 = none; 26.x: optional VarInt, encoded as value + 1
    bool is_flat;
    bool has_death = false;  // lastDeathLocation
    std::string_view death_dimension;
    BlockPos death_pos{};
    u32 portal_cooldown;
    u32 sea_level;
    bool online_mode;  // 26.x: new, sits before enforces_secure_chat
    bool enforces_secure_chat;

    usize bound() const {
        usize n = 72 + str_bound(dimension) + str_bound(death_dimension);
        for (auto d : dimensions) n += str_bound(d);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_be32(p, static_cast<u32>(entity_id));
        p = put_bool(p, hardcore);
        p = put_varint(p, static_cast<u32>(dimensions.size()));
        for (auto d : dimensions) p = put_str(p, d);
        p = put_varint(p, max_players);
        p = put_varint(p, view_distance);
        p = put_varint(p, simulation_distance);
        p = put_bool(p, reduced_debug_info);
        p = put_bool(p, show_death_screen);
        p = put_bool(p, limited_crafting);
        p = put_varint(p, dimension_type);
        p = put_str(p, dimension);
        p = put_varint(p, game_mode);
        p = put_varint(p, static_cast<u32>(previous_game_mode + 1));
        p = put_bool(p, is_flat);
        p = put_bool(p, has_death);
        if (has_death) p = put_be64(put_str(p, death_dimension), pack_block_pos(death_pos.x, death_pos.y, death_pos.z));
        p = put_varint(p, portal_cooldown);
        p = put_varint(p, sea_level);
        p = put_bool(p, online_mode);
        return put_bool(p, enforces_secure_chat);
    }
};

struct GameEvent {
    static constexpr u32 kId = ids::play::cb::kGameEvent;
    static constexpr u8 kNoRespawnBlockAvailable = 0;  // the client says its bed was missing or obstructed
    static constexpr u8 kStartRaining = 1;             // the client sets its rain level to 0 (to 1 at "stop"): the levels follow
    static constexpr u8 kStopRaining = 2;
    static constexpr u8 kChangeGameMode = 3;
    static constexpr u8 kWinGame = 4;          // param 0: the client shows the credits, and asks to come back behind them
    static constexpr u8 kRainLevelChange = 7;  // param: Level.rainLevel, 0 to 1
    static constexpr u8 kThunderLevelChange = 8;
    static constexpr u8 kPufferFishSting = 9;        // the client hears it, where its player is
    static constexpr u8 kGuardianElderEffect = 10;   // the client sees an elder guardian before it; param 1: and hears it
    static constexpr u8 kImmediateRespawn = 11;      // the game rule immediate_respawn is on (param 1): no death screen
    static constexpr u8 kLimitedCrafting = 12;       // the game rule limited_crafting is on (param 1) or off (0)
    static constexpr u8 kLevelChunksLoadStart = 13;  // client leaves "Loading terrain" after this + chunks
    u8 event;
    float param;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_f32(put_u8(p, event), param); }
};

// set_camera: whose eyes the client looks through - its own entity's, or another's (a spectator).
struct SetCamera {
    static constexpr u32 kId = ids::play::cb::kSetCamera;
    i32 entity_id;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, static_cast<u32>(entity_id)); }
};

// player_rotation (ClientboundPlayerRotationPacket, ServerPlayer.forceSetRotation - `/rotate`): how
// the player is to be turned, each angle in degrees and either where it is to look or (`relative`)
// what the client adds to where it looks.
struct PlayerRotation {
    static constexpr u32 kId = ids::play::cb::kPlayerRotation;
    float yaw;
    bool relative_yaw;
    float pitch;
    bool relative_pitch;
    usize bound() const { return 4 + 1 + 4 + 1; }
    u8* encode(u8* p) const { return put_bool(put_f32(put_bool(put_f32(p, yaw), relative_yaw), pitch), relative_pitch); }
};

// transfer (ClientboundTransferPacket, of the play state here - `/transfer`): the client leaves for
// another server, this host and port, and says there that it was sent (the handshake's intent 3).
// 26.4: behind them a map of strings, `properties`, for whoever sends a player on by a packet of its own: TransferCommand has
// none to give ("new ClientboundTransferPacket(hostName, port, Map.of())").
struct Transfer {
    static constexpr u32 kId = ids::play::cb::kTransfer;
    std::string_view host;
    u32 port;
    usize bound() const { return str_bound(host) + kVarIntMaxBytes + 1; }
    u8* encode(u8* p) const { return put_u8(put_varint(put_str(p, host), port), 0); }
};

// initialize_border (ClientboundInitializeBorderPacket): the world border of the level a player comes into - its middle, how wide
// it is and is to be, in how many ticks (none: it stands), how far from nought it may reach at all, and how near to it (in
// blocks) and how soon before it comes (in ticks: 26.x; they were seconds) a client is warned of it.
struct InitializeBorder {
    static constexpr u32 kId = ids::play::cb::kInitializeBorder;
    double center_x, center_z;
    double old_size, new_size;
    i64 lerp_time;
    u32 absolute_max_size;
    u32 warning_blocks, warning_time;
    usize bound() const { return 4 * 8 + kVarLongMaxBytes + 3 * kVarIntMaxBytes; }
    u8* encode(u8* p) const {
        p = put_f64(put_f64(put_f64(put_f64(p, center_x), center_z), old_size), new_size);
        p = put_varlong(p, static_cast<u64>(lerp_time));
        return put_varint(put_varint(put_varint(p, absolute_max_size), warning_blocks), warning_time);
    }
};
// ...and each of it that changes (PlayerList.addWorldborderListener), to who is in that level.
struct SetBorderCenter {
    static constexpr u32 kId = ids::play::cb::kSetBorderCenter;
    double x, z;
    usize bound() const { return 16; }
    u8* encode(u8* p) const { return put_f64(put_f64(p, x), z); }
};
struct SetBorderLerpSize {
    static constexpr u32 kId = ids::play::cb::kSetBorderLerpSize;
    double old_size, new_size;
    i64 lerp_time;  // ticks
    usize bound() const { return 16 + kVarLongMaxBytes; }
    u8* encode(u8* p) const { return put_varlong(put_f64(put_f64(p, old_size), new_size), static_cast<u64>(lerp_time)); }
};
struct SetBorderSize {
    static constexpr u32 kId = ids::play::cb::kSetBorderSize;
    double size;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_f64(p, size); }
};
struct SetBorderWarningDelay {
    static constexpr u32 kId = ids::play::cb::kSetBorderWarningDelay;
    u32 ticks;
    usize bound() const { return kVarIntMaxBytes; }
    u8* encode(u8* p) const { return put_varint(p, ticks); }
};
struct SetBorderWarningDistance {
    static constexpr u32 kId = ids::play::cb::kSetBorderWarningDistance;
    u32 blocks;
    usize bound() const { return kVarIntMaxBytes; }
    u8* encode(u8* p) const { return put_varint(p, blocks); }
};

// ticking_state (TickRateManager): ticks a second, and whether the world stands still.
struct TickingState {
    static constexpr u32 kId = ids::play::cb::kTickingState;
    float tick_rate;
    bool frozen;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_bool(put_f32(p, tick_rate), frozen); }
};

// ticking_step: how many ticks a world that stands still is still to step.
struct TickingStep {
    static constexpr u32 kId = ids::play::cb::kTickingStep;
    u32 steps;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, steps); }
};

// set_time. 26.x: no day time any more - the level's count of ticks, then the world clocks the
// sender has news of: a map of clock (its id in minecraft:world_clock) to ClockNetworkState -
// its ticks (a VarLong), the part of a tick it is into, and the rate it runs at, 0 for one that
// stands still. A client advances every clock it knows by itself (by the game time that passed,
// times the rate), so a packet without clocks keeps them all in step.
struct SetTime {
    static constexpr u32 kId = ids::play::cb::kSetTime;
    struct Clock {
        u32 id;
        i64 total_ticks;
        float partial_tick;
        float rate;
    };
    i64 game_time;
    std::span<const Clock> clocks;
    usize bound() const { return 8 + kVarIntMaxBytes + clocks.size() * (kVarIntMaxBytes + kVarLongMaxBytes + 8); }
    u8* encode(u8* p) const {
        p = put_be64(p, static_cast<u64>(game_time));
        p = put_varint(p, static_cast<u32>(clocks.size()));
        for (const Clock& c : clocks) {
            p = put_varint(p, c.id);
            p = put_varlong(p, static_cast<u64>(c.total_ticks));
            p = put_f32(p, c.partial_tick);
            p = put_f32(p, c.rate);
        }
        return p;
    }
};

// command_suggestions: the answer to command_suggestion `id` - what may stand in place of
// `length` chars of the line from `start` on (chars as Java counts them; the line as the client
// sent it, with its slash). An entry is a text and an optional tooltip, which nothing here has.
struct CommandSuggestions {
    static constexpr u32 kId = ids::play::cb::kCommandSuggestions;
    u32 id;
    u32 start, length;
    std::span<const std::string> texts;
    // Entry.tooltip: a component's tag for each, or nothing; none at all: nothing for any.
    std::span<const std::vector<u8>> tips = {};
    usize bound() const {
        usize n = 4 * kVarIntMaxBytes;
        for (const std::string& t : texts) n += str_bound(t) + 1;
        for (const std::vector<u8>& t : tips) n += t.size();
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(put_varint(p, id), start), length);
        p = put_varint(p, static_cast<u32>(texts.size()));
        for (usize i = 0; i < texts.size(); ++i) {
            const bool tip = i < tips.size() && !tips[i].empty();
            p = put_bool(put_str(p, texts[i]), tip);
            if (tip) p = put_bytes(p, tips[i].data(), tips[i].size());
        }
        return p;
    }
};

struct SetChunkCacheCenter {
    static constexpr u32 kId = ids::play::cb::kSetChunkCacheCenter;
    i32 x, z;
    usize bound() const { return 10; }
    u8* encode(u8* p) const { return put_varint(put_varint(p, static_cast<u32>(x)), static_cast<u32>(z)); }
};

struct PlayerPosition {  // server -> client teleport; client must answer with AcceptTeleportation
    static constexpr u32 kId = ids::play::cb::kPlayerPosition;
    u32 teleport_id;
    double x, y, z;
    double dx, dy, dz;
    float yaw, pitch;
    u32 relative_mask;  // bit per net.minecraft.world.entity.Relative; 0 = all absolute
    usize bound() const { return 5 + 48 + 8 + 4; }
    u8* encode(u8* p) const {
        p = put_varint(p, teleport_id);
        p = put_f64(p, x);
        p = put_f64(p, y);
        p = put_f64(p, z);
        p = put_f64(p, dx);
        p = put_f64(p, dy);
        p = put_f64(p, dz);
        p = put_f32(p, yaw);
        p = put_f32(p, pitch);
        return put_be32(p, relative_mask);
    }
};

struct PlayerAbilities {
    static constexpr u32 kId = ids::play::cb::kPlayerAbilities;
    static constexpr u8 kInvulnerable = 1, kFlying = 2, kCanFly = 4, kInstabuild = 8;
    u8 flags;
    float fly_speed = 0.05f;
    float walk_speed = 0.1f;
    usize bound() const { return 9; }
    u8* encode(u8* p) const { return put_f32(put_f32(put_u8(p, flags), fly_speed), walk_speed); }
};

struct SetDefaultSpawnPosition {
    static constexpr u32 kId = ids::play::cb::kSetDefaultSpawnPosition;
    std::string_view dimension;
    i32 x, y, z;
    float yaw, pitch;
    usize bound() const { return str_bound(dimension) + 16; }
    u8* encode(u8* p) const {
        p = put_str(p, dimension);
        p = put_be64(p, pack_block_pos(x, y, z));
        return put_f32(put_f32(p, yaw), pitch);
    }
};

struct KeepAlive {
    static constexpr u32 kId = ids::play::cb::kKeepAlive;
    u64 id;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_be64(p, id); }
};

struct SystemChat {
    static constexpr u32 kId = ids::play::cb::kSystemChat;
    std::string_view text;
    bool overlay = false;  // true = action bar
    usize bound() const { return nbt_text_bound(text) + 1; }
    u8* encode(u8* p) const { return put_bool(put_nbt_text(p, text), overlay); }
};

// The same two packets with a text component that is more than plain text: `component` is its
// tag, ready-made (text::Text::encode, text::transcode).
struct DisconnectComponent {
    static constexpr u32 kId = ids::play::cb::kDisconnect;
    std::span<const u8> component;
    usize bound() const { return component.size(); }
    u8* encode(u8* p) const { return put_bytes(p, component.data(), component.size()); }
};
struct SystemChatComponent {
    static constexpr u32 kId = ids::play::cb::kSystemChat;
    std::span<const u8> component;
    bool overlay = false;
    usize bound() const { return component.size() + 1; }
    u8* encode(u8* p) const { return put_bool(put_bytes(p, component.data(), component.size()), overlay); }
};

// ChatType.Bound, as the last fields of player_chat and disguised_chat: the chat type as a
// holder (its id in minecraft:chat_type + 1; 0 would be a type spelled out), the sender's name,
// and for a whisper the name of whom it goes to. `name` and `target` are components' tags;
// an empty `target` is none.
struct ChatTypeBound {
    u32 chat_type;
    std::span<const u8> name;
    std::span<const u8> target = {};
    usize bound() const { return kVarIntMaxBytes + name.size() + 1 + target.size(); }
    u8* encode(u8* p) const {
        p = put_varint(p, chat_type + 1);
        p = put_bytes(p, name.data(), name.size());
        p = put_bool(p, !target.empty());
        if (!target.empty()) p = put_bytes(p, target.data(), target.size());
        return p;
    }
};

// player_chat without its first field. ClientboundPlayerChatPacket is: globalIndex (a VarInt,
// counted per recipient - which is why it is not in here: proto::frame_stored puts it in front
// of these bytes for each of them), sender, index, an optional 256-byte signature,
// SignedMessageBody.Packed (content of at most 256 chars, timestamp in ms, salt, a list of at
// most 20 packed signatures of what the sender last saw), an optional component for what the
// server made of the content, FilterMask (a VarInt type: 0 passes everything), ChatType.Bound.
//
// Of a message that is signed the list is each recipient's own too - a signature its client has by number is that number
// (MessageSignature.Packed) -, and what stands before it and behind it is not: `before`, `behind`. One without a signature
// (PlayerChatMessage.unsigned: index 0, salt 0, nothing seen) is the same for everybody: `encode`.
struct PlayerChatTail {
    static constexpr u32 kId = ids::play::cb::kPlayerChat;
    Uuid sender;
    std::string_view content;
    i64 timestamp;                         // when it was said, in milliseconds: by its sender's clock if signed, else by ours
    std::span<const u8> unsigned_content;  // a component's tag; empty: the content is all there is
    ChatTypeBound type;
    u32 index = 0;                  // SignedMessageLink.index: which of its sender's session it is
    const u8* signature = nullptr;  // 256 bytes; null: none
    i64 salt = 0;
    static constexpr u32 kSignature = 256;  // MessageSignature.BYTES

    usize before_bound() const { return 16 + kVarIntMaxBytes + 1 + kSignature + str_bound(content) + 8 + 8; }
    u8* before(u8* p) const {
        p = put_uuid(p, sender);
        p = put_varint(p, index);
        p = put_bool(p, signature != nullptr);
        if (signature) p = put_bytes(p, signature, kSignature);
        p = put_str(p, content);
        p = put_be64(p, static_cast<u64>(timestamp));
        return put_be64(p, static_cast<u64>(salt));
    }
    usize behind_bound() const { return 1 + unsigned_content.size() + 1 + type.bound(); }
    u8* behind(u8* p) const {
        p = put_bool(p, !unsigned_content.empty());
        if (!unsigned_content.empty()) p = put_bytes(p, unsigned_content.data(), unsigned_content.size());
        p = put_varint(p, 0);  // FilterMask.PASS_THROUGH
        return type.encode(p);
    }
    usize bound() const { return before_bound() + 1 + behind_bound(); }
    u8* encode(u8* p) const { return behind(put_varint(before(p), 0)); }  // (LastSeenMessages.Packed: no entries)
};

// A chat message that is nobody's: what the console says, what a command says for a player that
// did not sign it. The client shows `message` decorated by the chat type, without a sender.
struct DisguisedChat {
    static constexpr u32 kId = ids::play::cb::kDisguisedChat;
    std::span<const u8> message;  // a component's tag
    ChatTypeBound type;
    usize bound() const { return message.size() + type.bound(); }
    u8* encode(u8* p) const { return type.encode(put_bytes(p, message.data(), message.size())); }
};

struct PlayPong {  // answer to serverbound ping_request (F3 ping graph)
    static constexpr u32 kId = ids::play::cb::kPongResponse;
    u64 time;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_be64(p, time); }
};

struct ChunkBatchStart {
    static constexpr u32 kId = ids::play::cb::kChunkBatchStart;
    usize bound() const { return 0; }
    u8* encode(u8* p) const { return p; }
};
struct ChunkBatchFinished {
    static constexpr u32 kId = ids::play::cb::kChunkBatchFinished;
    u32 count;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, count); }
};
struct ForgetLevelChunk {
    static constexpr u32 kId = ids::play::cb::kForgetLevelChunk;
    i32 x, z;
    usize bound() const { return 8; }
    u8* encode(u8* p) const {  // ChunkPos.pack(): z in the high word
        return put_be64(p, (static_cast<u64>(static_cast<u32>(z)) << 32) | static_cast<u32>(x));
    }
};

// ClientboundChunksBiomesPacket: the biomes of chunks the client has are others than it was sent them with (`/fillbiome`) - of
// each its place and, behind their length, the biomes of its sections (world::put_chunk_biomes; at most 2097152 bytes a chunk).
struct ChunksBiomes {
    static constexpr u32 kId = ids::play::cb::kChunksBiomes;
    struct Chunk {
        i32 x, z;
        std::span<const u8> biomes;
    };
    std::span<const Chunk> chunks;
    usize bound() const {
        usize n = kVarIntMaxBytes;
        for (const Chunk& c : chunks) n += 8 + kVarIntMaxBytes + c.biomes.size();
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(chunks.size()));
        for (const Chunk& c : chunks) {
            p = put_be64(p, (static_cast<u64>(static_cast<u32>(c.z)) << 32) | static_cast<u32>(c.x));
            p = put_varint(p, static_cast<u32>(c.biomes.size()));
            p = put_bytes(p, c.biomes.data(), c.biomes.size());
        }
        return p;
    }
};

// ---- block changes (ChunkHolder.broadcastChanges): one changed block in a section goes out as
// block_update, several as one section_blocks_update.
struct BlockUpdate {
    static constexpr u32 kId = ids::play::cb::kBlockUpdate;
    i32 x, y, z;
    u32 state;  // block state id
    usize bound() const { return 8 + 5; }
    u8* encode(u8* p) const { return put_varint(put_be64(p, pack_block_pos(x, y, z)), state); }
};
struct SectionBlocksUpdate {
    static constexpr u32 kId = ids::play::cb::kSectionBlocksUpdate;
    i32 sx, sy, sz;                  // section coordinates (block >> 4)
    std::span<const u16> positions;  // inside the section: x<<8 | z<<4 | y  (SectionPos.sectionRelativePos)
    std::span<const u16> states;     // parallel to positions
    usize bound() const { return 8 + 5 + positions.size() * kVarLongMaxBytes; }
    u8* encode(u8* p) const {
        p = put_be64(p, pack_section_pos(sx, sy, sz));
        p = put_varint(p, static_cast<u32>(positions.size()));
        for (usize i = 0; i < positions.size(); ++i) p = put_varlong(p, (static_cast<u64>(states[i]) << 12) | positions[i]);
        return p;
    }
};
// Tells the client its predicted block changes up to `sequence` are settled: whatever the server
// sent for those positions is the truth. Sent once per tick (ServerGamePacketListenerImpl.tick).
struct BlockChangedAck {
    static constexpr u32 kId = ids::play::cb::kBlockChangedAck;
    i32 sequence;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, static_cast<u32>(sequence)); }
};

// player_info_update carrying the actions a fresh tab-list entry needs, for any number of players.
struct PlayerInfoEntry {
    std::span<const u8> profile_wire;  // put_profile_wire() output
    u8 game_mode;
    bool listed;
    u32 latency_ms;
};
struct PlayerInfoAdd {
    static constexpr u32 kId = ids::play::cb::kPlayerInfoUpdate;
    // Action ordinals: ADD_PLAYER 0, INITIALIZE_CHAT 1, UPDATE_GAME_MODE 2, UPDATE_LISTED 3,
    // UPDATE_LATENCY 4, UPDATE_DISPLAY_NAME 5, UPDATE_LIST_ORDER 6, UPDATE_HAT 7.
    static constexpr u8 kActions = (1 << 0) | (1 << 2) | (1 << 3) | (1 << 4);
    std::span<const PlayerInfoEntry> entries;
    usize bound() const {
        usize n = 1 + 5;
        for (const auto& e : entries) n += e.profile_wire.size() + 5 + 1 + 5;
        return n;
    }
    u8* encode(u8* p) const {
        p = put_u8(p, kActions);  // EnumSet<Action> as a fixed 8-bit set
        p = put_varint(p, static_cast<u32>(entries.size()));
        for (const auto& e : entries) {  // per entry: uuid, then each action's data in ordinal order
            p = put_bytes(p, e.profile_wire.data(), e.profile_wire.size());
            p = put_varint(p, e.game_mode);
            p = put_bool(p, e.listed);
            p = put_varint(p, e.latency_ms);
        }
        return p;
    }
};
// player_info_update with UPDATE_GAME_MODE alone: the mode of one player who is in the list.
struct PlayerInfoGameMode {
    static constexpr u32 kId = ids::play::cb::kPlayerInfoUpdate;
    static constexpr u8 kActions = 1 << 2;
    Uuid uuid;
    u8 game_mode;
    usize bound() const { return 1 + 1 + 16 + 1; }
    u8* encode(u8* p) const { return put_varint(put_uuid(put_varint(put_u8(p, kActions), 1), uuid), game_mode); }
};
// ...and with UPDATE_LATENCY alone: how long the answers of those in the list take, of any number of them.
struct PlayerLatency {
    Uuid uuid;
    u32 latency_ms;
};
struct PlayerInfoLatency {
    static constexpr u32 kId = ids::play::cb::kPlayerInfoUpdate;
    static constexpr u8 kActions = 1 << 4;
    std::span<const PlayerLatency> entries;
    usize bound() const { return 1 + 5 + entries.size() * (16 + 5); }
    u8* encode(u8* p) const {
        p = put_varint(put_u8(p, kActions), static_cast<u32>(entries.size()));
        for (const PlayerLatency& e : entries) p = put_varint(put_uuid(p, e.uuid), e.latency_ms);
        return p;
    }
};
// ...and with INITIALIZE_CHAT alone: the chat session of those in the list (RemoteChatSession.Data as chat_session_update
// brought it - ChatSessionUpdate::encoded), or that one has none.
struct PlayerChatSession {
    Uuid uuid;
    std::span<const u8> session;  // empty: none
};
struct PlayerInfoChat {
    static constexpr u32 kId = ids::play::cb::kPlayerInfoUpdate;
    static constexpr u8 kActions = 1 << 1;
    std::span<const PlayerChatSession> entries;
    usize bound() const {
        usize n = 1 + 5;
        for (const PlayerChatSession& e : entries) n += 16 + 1 + e.session.size();
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(put_u8(p, kActions), static_cast<u32>(entries.size()));
        for (const PlayerChatSession& e : entries) {
            p = put_bool(put_uuid(p, e.uuid), !e.session.empty());  // writeNullable
            if (!e.session.empty()) p = put_bytes(p, e.session.data(), e.session.size());
        }
        return p;
    }
};
struct PlayerInfoRemove {
    static constexpr u32 kId = ids::play::cb::kPlayerInfoRemove;
    Uuid uuid;
    usize bound() const { return 21; }
    u8* encode(u8* p) const { return put_uuid(put_varint(p, 1), uuid); }
};

// ---------------------------------------------------------------- entities
// Layouts from the 26.3 jar, then compared byte for byte with what a vanilla 26.3 server sent for
// the same situations (the captured packets are the test vectors in tests/unit/wire_test.cpp).

// Both ends of a bundle: the client applies everything in between within one frame. Vanilla
// wraps what a player is told when an entity enters its view (ServerEntity.addPairing).
struct BundleDelimiter {
    static constexpr u32 kId = ids::play::cb::kBundleDelimiter;
    usize bound() const { return 0; }
    u8* encode(u8* p) const { return p; }
};

struct AddEntity {
    static constexpr u32 kId = ids::play::cb::kAddEntity;
    i32 id;
    Uuid uuid;
    u32 type;  // entity_type registry id
    double x, y, z;
    double vx, vy, vz;            // 26.x: an LpVec3 in front of the rotation (was three shorts at the end)
    u8 x_rot, y_rot, y_head_rot;  // packed degrees, pitch first
    u32 data;                     // per type; 0 for players and mobs
    usize bound() const { return 5 + 16 + 5 + 24 + kLpVec3MaxBytes + 3 + 5; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(id));
        p = put_uuid(p, uuid);
        p = put_varint(p, type);
        p = put_f64(p, x);
        p = put_f64(p, y);
        p = put_f64(p, z);
        p = put_lp_vec3(p, vx, vy, vz);
        p = put_u8(p, x_rot);
        p = put_u8(p, y_rot);
        p = put_u8(p, y_head_rot);
        return put_varint(p, data);
    }
};

// remove_entities carrying one id, which is how ServerEntity.removePairing sends it.
struct RemoveEntity {
    static constexpr u32 kId = ids::play::cb::kRemoveEntities;
    i32 id;
    usize bound() const { return 1 + 5; }
    u8* encode(u8* p) const { return put_varint(put_varint(p, 1), static_cast<u32>(id)); }
};

// A position change relative to what the client was last told (VecDelta), in 1/4096 block.
// 26.x: the on-ground flag became a VarInt "properties" that also counts steps; a delta is either
// one plain triple (no steps) or a path of steps, each saying how many server ticks it took. We
// only ever send a path of one step, which is what vanilla sends for every living entity.
// 26.4: a path says in front of its steps whether the client is to begin it now (VecDelta.Stepped.startImmediately), and
// forget what of the way it was told before it has not gone yet; behind its steps in a PositionPath.
inline constexpr usize kVecDeltaMaxBytes = 1 + 1 + 5 + 6;
ALWAYS_INLINE u8* put_vec_delta(u8* p, bool on_ground, u32 ticks, bool at_once, i16 dx, i16 dy, i16 dz) {
    p = put_u8(p, static_cast<u8>((on_ground ? 1 : 0) | (ticks ? 2 : 0)));  // on ground | step count << 1
    if (ticks) p = put_varint(put_bool(p, at_once), ticks);
    p = put_be16(p, static_cast<u16>(dx));
    p = put_be16(p, static_cast<u16>(dy));
    return put_be16(p, static_cast<u16>(dz));
}
struct MoveEntityPos {
    static constexpr u32 kId = ids::play::cb::kMoveEntityPos;
    i32 id;
    bool on_ground;
    u32 ticks;     // 0: plain delta; otherwise one step that took this many ticks
    bool at_once;  // ...startImmediately
    i16 dx, dy, dz;
    usize bound() const { return 5 + kVecDeltaMaxBytes; }
    u8* encode(u8* p) const { return put_vec_delta(put_varint(p, static_cast<u32>(id)), on_ground, ticks, at_once, dx, dy, dz); }
};
struct MoveEntityPosRot {
    static constexpr u32 kId = ids::play::cb::kMoveEntityPosRot;
    i32 id;
    bool on_ground;
    u32 ticks;
    bool at_once;
    i16 dx, dy, dz;
    u8 y_rot, x_rot;  // packed degrees, yaw first
    usize bound() const { return 5 + kVecDeltaMaxBytes + 2; }
    u8* encode(u8* p) const {
        p = put_vec_delta(put_varint(p, static_cast<u32>(id)), on_ground, ticks, at_once, dx, dy, dz);
        return put_u8(put_u8(p, y_rot), x_rot);
    }
};
struct MoveEntityRot {
    static constexpr u32 kId = ids::play::cb::kMoveEntityRot;
    i32 id;
    bool on_ground;  // 26.x: in front of the angles (was behind them)
    u8 y_rot, x_rot;
    usize bound() const { return 5 + 3; }
    u8* encode(u8* p) const { return put_u8(put_u8(put_bool(put_varint(p, static_cast<u32>(id)), on_ground), y_rot), x_rot); }
};

// The absolute form, for when a delta cannot say it: too far for shorts, the on-ground state
// flipped, or 400 updates passed. 26.x: carries a PositionPath (type, then a point or steps)
// instead of position + velocity. 26.4: and how its head is turned, which is so sent (no rotate_head behind it).
struct EntityPositionSync {
    static constexpr u32 kId = ids::play::cb::kEntityPositionSync;
    i32 id;
    u32 ticks;     // 0: PositionPath.Linear; otherwise Stepped with one step of this many ticks
    bool at_once;  // ...startImmediately: behind the steps, where a VecDelta has it in front of them
    double x, y, z;
    float y_rot, x_rot, y_head_rot;  // degrees, not packed
    bool on_ground;
    usize bound() const { return 5 + 2 + 24 + 5 + 1 + 12 + 1; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(id));
        p = put_u8(p, ticks ? 1 : 0);  // PositionPath.Type
        if (ticks) p = put_u8(p, 1);   // number of steps
        p = put_f64(p, x);
        p = put_f64(p, y);
        p = put_f64(p, z);
        if (ticks) p = put_bool(put_varint(p, ticks), at_once);
        p = put_f32(put_f32(put_f32(p, y_rot), x_rot), y_head_rot);
        return put_bool(p, on_ground);
    }
};

// ClientboundSetPassengersPacket: who sits on an entity, in order - all of them, each time (writeVarIntArray). An id the client
// does not know it passes over.
struct SetPassengers {
    static constexpr u32 kId = ids::play::cb::kSetPassengers;
    i32 vehicle;
    std::span<const i32> passengers;
    usize bound() const { return 2 * kVarIntMaxBytes + passengers.size() * kVarIntMaxBytes; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(vehicle));
        p = put_varint(p, static_cast<u32>(passengers.size()));
        for (const i32 id : passengers) p = put_varint(p, static_cast<u32>(id));
        return p;
    }
};

// ClientboundMoveVehiclePacket, to who steers one: it is there, whatever its client has made of it (PositionAndRotation).
struct MoveVehicle {
    static constexpr u32 kId = ids::play::cb::kMoveVehicle;
    double x, y, z;
    float yaw, pitch;
    usize bound() const { return 3 * 8 + 2 * 4; }
    u8* encode(u8* p) const { return put_f32(put_f32(put_f64(put_f64(put_f64(p, x), y), z), yaw), pitch); }
};

// ClientboundPlayerLookAtPacket: the player is to turn to a place, by its own reckoning - from
// its feet or its eyes (EntityAnchorArgument.Anchor as writeEnum: a VarInt, feet 0, eyes 1). With
// `at_entity` the place is that anchor of an entity, wherever the client has it; the coordinates
// are for a client that does not know the entity.
struct PlayerLookAt {
    static constexpr u32 kId = ids::play::cb::kPlayerLookAt;
    u32 from_anchor;
    double x, y, z;
    bool at_entity = false;
    i32 entity = 0;
    u32 to_anchor = 0;
    usize bound() const { return 1 + 24 + 1 + 5 + 1; }
    u8* encode(u8* p) const {
        p = put_varint(p, from_anchor);
        p = put_f64(p, x);
        p = put_f64(p, y);
        p = put_f64(p, z);
        p = put_bool(p, at_entity);
        if (!at_entity) return p;
        p = put_varint(p, static_cast<u32>(entity));
        return put_varint(p, to_anchor);
    }
};

// An entity put somewhere at once, outside the tracker's own updates: what a teleport command
// does to an entity that clients move by themselves (Entity.sendTeleportTransitionToPlayers).
// A PositionMoveRotation - position, velocity, angles in degrees - then which of those are
// offsets (a set of net.minecraft.world.entity.Relative as an int: none, here) and on-ground.
struct TeleportEntity {
    static constexpr u32 kId = ids::play::cb::kTeleportEntity;
    i32 id;
    double x, y, z;
    double dx, dy, dz;
    float y_rot, x_rot;
    u32 relative_mask;
    bool on_ground;
    usize bound() const { return 5 + 48 + 8 + 4 + 1; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(id));
        p = put_f64(p, x);
        p = put_f64(p, y);
        p = put_f64(p, z);
        p = put_f64(p, dx);
        p = put_f64(p, dy);
        p = put_f64(p, dz);
        p = put_f32(p, y_rot);
        p = put_f32(p, x_rot);
        p = put_be32(p, relative_mask);
        return put_bool(p, on_ground);
    }
};

// debug/event (ClientboundDebugEventPacket): what an operator who asked (debug_subscription_request) is told of a thing that
// happens and is over - a DebugSubscription.Event: the subscription's id in minecraft:debug_subscription, then its value. Here
// of game_events alone, a DebugGameEventInfo: the event's id in minecraft:game_event (holderRegistry: a VarInt) and three
// doubles.
struct DebugGameEvent {
    static constexpr u32 kId = ids::play::cb::kDebugEvent;
    u32 subscription;
    u32 event;
    double x, y, z;
    usize bound() const { return 5 + 5 + 24; }
    u8* encode(u8* p) const { return put_f64(put_f64(put_f64(put_varint(put_varint(p, subscription), event), x), y), z); }
};

// debug/entity_value (ClientboundDebugEntityValuePacket): what an operator who asked is told of an entity
// (debug_subscription_request). The entity's id, then a DebugSubscription.Update: the subscription's id in
// minecraft:debug_subscription (a VarInt: the codec is a dispatch), whether there is a value (Optional), and
// the value by the subscription's own codec - here as the bytes of it (put_debug_goals, DebugPath, DebugBrain below).
struct DebugEntityValue {
    static constexpr u32 kId = ids::play::cb::kDebugEntityValue;
    i32 id;
    u32 subscription;
    bool has_value;
    std::span<const u8> value;
    usize bound() const { return 5 + 5 + 1 + value.size(); }
    u8* encode(u8* p) const {
        p = put_bool(put_varint(put_varint(p, static_cast<u32>(id)), subscription), has_value);
        if (has_value && !value.empty()) {
            std::memcpy(p, value.data(), value.size());
            p += value.size();
        }
        return p;
    }
};
// ...the value of goal_selectors, DebugGoalInfo: a list of DebugGoal - the priority (VarInt), whether it runs,
// and the simple name of the goal's class (a string of at most 255).
struct DebugGoal {
    u32 priority;
    bool running;
    std::string_view name;
};
inline usize debug_goals_bound(std::span<const DebugGoal> goals) {
    usize n = 5;
    for (const DebugGoal& g : goals) n += 5 + 1 + str_bound(g.name);
    return n;
}
inline u8* put_debug_goals(u8* p, std::span<const DebugGoal> goals) {
    p = put_varint(p, static_cast<u32>(goals.size()));
    for (const DebugGoal& g : goals) p = put_str(put_bool(put_varint(p, g.priority), g.running), g.name);
    return p;
}
// ...and the value of entity_paths, DebugPathInfo: the Path (Path.DEBUG_STREAM_CODEC: reached, nextNodeIndex as
// an int, the target as a block position, the nodes, then Path.DebugData - the open set, the closed set, the
// targets), getMaxDistanceToWaypoint and (26.4) stuckCountdown, a VarInt. A node is Node.DEBUG_STREAM_CODEC: x, y, z as ints,
// walkedDistance, costMalus, closed, the PathType's id (a VarInt), f. (A Target's is the same.)
struct DebugNode {
    i32 x, y, z;
    float walked, malus;
    bool closed;
    u32 type;
    float f;
};
struct DebugPath {
    bool reached;
    i32 next;
    i32 tx, ty, tz;
    std::span<const DebugNode> nodes, open, closed, targets;
    float max_node_distance;
    i32 stuck_countdown;
    static constexpr usize kNodeBound = 12 + 4 + 4 + 1 + 5 + 4;
    usize bound() const {
        return 1 + 4 + 8 + 4 * 5 + (nodes.size() + open.size() + closed.size() + targets.size()) * kNodeBound + 4 +
               kVarIntMaxBytes;
    }
    static u8* put_nodes(u8* p, std::span<const DebugNode> list) {
        p = put_varint(p, static_cast<u32>(list.size()));
        for (const DebugNode& n : list) {
            p = put_be32(put_be32(put_be32(p, static_cast<u32>(n.x)), static_cast<u32>(n.y)), static_cast<u32>(n.z));
            p = put_f32(put_varint(put_bool(put_f32(put_f32(p, n.walked), n.malus), n.closed), n.type), n.f);
        }
        return p;
    }
    u8* encode(u8* p) const {
        p = put_be64(put_be32(put_bool(p, reached), static_cast<u32>(next)), pack_block_pos(tx, ty, tz));
        p = put_f32(put_nodes(put_nodes(put_nodes(put_nodes(p, nodes), open), closed), targets), max_node_distance);
        return put_varint(p, static_cast<u32>(stuck_countdown));
    }
};
// ...and the value of bees, DebugBeeInfo: its hive and its flower (optional block positions), for how many ticks it has been on
// its way to either (a VarInt), and the hives it has given up on (a list of block positions).
struct DebugBee {
    const BlockPos *hive, *flower;  // null: it has none
    i32 travel_ticks;
    std::span<const BlockPos> blacklist;
    usize bound() const { return 2 * (1 + 8) + 2 * kVarIntMaxBytes + 8 * blacklist.size(); }
    u8* encode(u8* p) const {
        for (const BlockPos* at : {hive, flower}) {
            p = put_bool(p, at != nullptr);
            if (at) p = put_be64(p, pack_block_pos(at->x, at->y, at->z));
        }
        p = put_varint(p, static_cast<u32>(travel_ticks));
        p = put_varint(p, static_cast<u32>(blacklist.size()));
        for (const BlockPos at : blacklist) p = put_be64(p, pack_block_pos(at.x, at.y, at.z));
        return p;
    }
};
// ...and the value of brains, DebugBrainDump (STREAM_CODEC): the entity's name to a debug screen; a villager's
// profession and experience (an int); health and the most of it (floats); a villager's inventory; whether it
// wants a golem; a warden's anger (an int); then four lists of strings - the active activities, the behaviours
// that run, a line a memory, a villager's gossips - and two sets of block positions: the places a villager
// knows, and those it may come to know.
struct DebugBrain {
    std::string_view name;
    float health, max_health;
    std::span<const std::string> activities, behaviors, memories;
    std::string_view profession = {}, inventory = {};
    i32 xp = 0;
    bool wants_golem = false;
    i32 anger = -1;
    std::span<const std::string> gossips = {};
    std::span<const BlockPos> places = {}, potential_places = {};  // pois, potentialPois
    static usize list_bound(std::span<const std::string> list) {
        usize n = 5;
        for (const std::string& s : list) n += str_bound(s);
        return n;
    }
    static u8* put_list(u8* p, std::span<const std::string> list) {
        p = put_varint(p, static_cast<u32>(list.size()));
        for (const std::string& s : list) p = put_str(p, s);
        return p;
    }
    static u8* put_places(u8* p, std::span<const BlockPos> set) {
        p = put_varint(p, static_cast<u32>(set.size()));
        for (const BlockPos& at : set) p = put_be64(p, pack_block_pos(at.x, at.y, at.z));
        return p;
    }
    usize bound() const {
        return str_bound(name) + str_bound(profession) + 4 + 4 + 4 + str_bound(inventory) + 1 + 4 + list_bound(activities) +
               list_bound(behaviors) + list_bound(memories) + list_bound(gossips) + 5 + 8 * places.size() + 5 +
               8 * potential_places.size();
    }
    u8* encode(u8* p) const {
        p = put_be32(put_str(put_str(p, name), profession), static_cast<u32>(xp));
        p = put_str(put_f32(put_f32(p, health), max_health), inventory);
        p = put_be32(put_bool(p, wants_golem), static_cast<u32>(anger));
        p = put_list(put_list(put_list(put_list(p, activities), behaviors), memories), gossips);
        return put_places(put_places(p, places), potential_places);
    }
};

// ...and the value of breezes, DebugBreezeInfo: whom it is after (its id: an optional VarInt) and where it means to jump (an
// optional block position).
struct DebugBreeze {
    bool has_target;
    i32 target;
    bool jumps;
    BlockPos to;
    static constexpr usize bound() { return 1 + 5 + 1 + 8; }
    u8* encode(u8* p) const {
        p = put_bool(p, has_target);
        if (has_target) p = put_varint(p, static_cast<u32>(target));
        p = put_bool(p, jumps);
        return jumps ? put_be64(p, pack_block_pos(to.x, to.y, to.z)) : p;
    }
};

struct RotateHead {
    static constexpr u32 kId = ids::play::cb::kRotateHead;
    i32 id;
    u8 y_head_rot;
    usize bound() const { return 5 + 1; }
    u8* encode(u8* p) const { return put_u8(put_varint(p, static_cast<u32>(id)), y_head_rot); }
};

struct SetEntityMotion {
    static constexpr u32 kId = ids::play::cb::kSetEntityMotion;
    i32 id;
    double vx, vy, vz;  // 26.x: LpVec3 (was three shorts)
    usize bound() const { return 5 + kLpVec3MaxBytes; }
    u8* encode(u8* p) const { return put_lp_vec3(put_varint(p, static_cast<u32>(id)), vx, vy, vz); }
};

// add_entity_motion (26.4: ClientboundAddEntityMotionPacket): what the client is to add to the velocity of an entity it moves
// itself - its own player, or what that steers -, thrown by an explosion (ServerExplosion.hurtEntities, the one that sends it).
struct AddEntityMotion {
    static constexpr u32 kId = ids::play::cb::kAddEntityMotion;
    i32 id;
    double x, y, z;
    usize bound() const { return 5 + kLpVec3MaxBytes; }
    u8* encode(u8* p) const { return put_lp_vec3(put_varint(p, static_cast<u32>(id)), x, y, z); }
};

// projectile_power (ClientboundProjectilePowerPacket): what an AbstractHurtingProjectile speeds up by a tick - its
// accelerationPower, which a client moves it with between updates. ServerEntity sends it behind every velocity of
// one, the two in a bundle.
struct ProjectilePower {
    static constexpr u32 kId = ids::play::cb::kProjectilePower;
    i32 id;
    double power;
    usize bound() const { return 5 + 8; }
    u8* encode(u8* p) const { return put_f64(put_varint(p, static_cast<u32>(id)), power); }
};

// set_entity_data: entries [u8 accessor][VarInt serializer][value], closed by 0xFF. The writers
// below cover the value types the server sets itself; `entries` is their concatenation.
inline constexpr usize kEntityDataEntryMax = 1 + 1 + 5;
ALWAYS_INLINE u8* put_entity_byte(u8* p, u32 accessor, u8 v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kByte);
    p[2] = v;
    return p + 3;
}
ALWAYS_INLINE u8* put_entity_float(u8* p, u32 accessor, float v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kFloat);
    return put_f32(p + 2, v);
}
// Every serializer whose value is one VarInt: INT, POSE, HUMANOID_ARM, ...
ALWAYS_INLINE u8* put_entity_varint(u8* p, u32 accessor, u32 serializer, u32 v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(serializer);
    return put_varint(p + 2, v);
}
// LONG: "ByteBufCodecs.VAR_LONG" - one below nought takes all ten bytes, more than kEntityDataEntryMax allows for.
ALWAYS_INLINE u8* put_entity_long(u8* p, u32 accessor, i64 v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kLong);
    return put_varlong(p + 2, static_cast<u64>(v));
}
ALWAYS_INLINE u8* put_entity_bool(u8* p, u32 accessor, bool v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kBoolean);
    p[2] = v;
    return p + 3;
}
// BLOCK_POS: `packed` is the position as pack_block_pos has it.
// OPTIONAL_COMPONENT: whether there is one, and the text component as a tag (a custom name).
ALWAYS_INLINE u8* put_entity_optional_component(u8* p, u32 accessor, std::span<const u8> tag) {
    p = put_u8(put_u8(p, static_cast<u8>(accessor)), static_cast<u8>(entity_data::serializer::kOptionalComponent));
    p = put_u8(p, !tag.empty());
    return tag.empty() ? p : put_bytes(p, tag.data(), tag.size());
}
// ROTATIONS: three floats, degrees about x, y and z (an armor stand's pose).
ALWAYS_INLINE u8* put_entity_rotations(u8* p, u32 accessor, const float* xyz) {
    p = put_u8(put_u8(p, static_cast<u8>(accessor)), static_cast<u8>(entity_data::serializer::kRotations));
    return put_f32(put_f32(put_f32(p, xyz[0]), xyz[1]), xyz[2]);
}
ALWAYS_INLINE u8* put_entity_block_pos(u8* p, u32 accessor, u64 packed) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kBlockPos);
    return put_be64(p + 2, packed);
}
// OPTIONAL_BLOCK_POS (LivingEntity.SLEEPING_POS_ID): "BlockPos.STREAM_CODEC.apply(ByteBufCodecs::optional)" -
// whether there is one, and then the position. Eleven bytes at most.
ALWAYS_INLINE u8* put_entity_optional_block_pos(u8* p, u32 accessor, bool present, u64 packed) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kOptionalBlockPos);
    p[2] = present ? 1 : 0;
    return present ? put_be64(p + 3, packed) : p + 3;
}
// OPTIONAL_LIVING_ENTITY_REFERENCE (TamableAnimal.DATA_OWNERUUID_ID): "EntityReference.streamCodec().apply(ByteBufCodecs::
// optional)" - whether there is anybody, and then who: a UUID. Nineteen bytes at most.
ALWAYS_INLINE u8* put_entity_optional_reference(u8* p, u32 accessor, bool present, const Uuid& who) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kOptionalLivingEntityReference);
    p[2] = present ? 1 : 0;
    return present ? put_uuid(p + 3, who) : p + 3;
}
// PARTICLES (LivingEntity.DATA_EFFECT_PARTICLES): "ParticleTypes.STREAM_CODEC.apply(ByteBufCodecs.list())" -
// how many, and of each its type and that type's options: none for a SimpleParticleType, the colour
// as an int (ARGB) for a ColorParticleOption - which `coloured` is the one type of here. An element
// is {type, argb}; 2 + 5 + 9 bytes an element at most.
template <class Particles>
ALWAYS_INLINE u8* put_entity_particles(u8* p, u32 accessor, const Particles& particles, u32 coloured) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kParticles);
    p = put_varint(p + 2, static_cast<u32>(particles.size()));
    for (const auto& particle : particles) {
        p = put_varint(p, particle.type);
        if (particle.type == coloured) p = put_be32(p, particle.argb);
    }
    return p;
}
// PARTICLE (AreaEffectCloud.DATA_PARTICLE): "ParticleTypes.STREAM_CODEC" - its type and that type's options, as they were
// written when it was set. 2 + its bytes.
ALWAYS_INLINE u8* put_entity_particle(u8* p, u32 accessor, std::span<const u8> particle) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kParticle);
    return put_bytes(p + 2, particle.data(), particle.size());
}
// VILLAGER_DATA (VillagerData.STREAM_CODEC): which kind of villager it is and of which trade - an id each, of
// villager_type and villager_profession ("ByteBufCodecs.holderRegistry") -, and its level. Nine bytes at most.
ALWAYS_INLINE u8* put_entity_villager_data(u8* p, u32 accessor, u32 type, u32 profession, i32 level) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kVillagerData);
    return put_varint(put_varint(put_varint(p + 2, type), profession), static_cast<u32>(level));
}
// ITEM_STACK: the one value here without a fixed size - 2 + item_bound() bytes.
ALWAYS_INLINE u8* put_entity_item(u8* p, u32 accessor, const ItemView& v) {
    p[0] = static_cast<u8>(accessor);
    p[1] = static_cast<u8>(entity_data::serializer::kItemStack);
    return put_item(p + 2, v);
}
struct SetEntityData {
    static constexpr u32 kId = ids::play::cb::kSetEntityData;
    i32 id;
    std::span<const u8> entries;
    usize bound() const { return 5 + entries.size() + 1; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(id));
        p = put_bytes(p, entries.data(), entries.size());
        return put_u8(p, 0xFF);
    }
};

// What a living entity holds and wears, slot by slot: [slot | 0x80 while more follow][stack].
// Sent whole (the non-empty slots) when the entity enters someone's view, and for the slots
// that changed afterwards (LivingEntity.detectEquipmentUpdates).
struct EquipmentEntry {
    u8 slot;  // EquipmentSlot ordinal
    ItemView item;
};
struct SetEquipment {
    static constexpr u32 kId = ids::play::cb::kSetEquipment;
    i32 id;
    std::span<const EquipmentEntry> slots;  // at least one: the list has no length, only "more follow" bits
    usize bound() const {
        usize n = 5;
        for (const auto& e : slots) n += 1 + item_bound(e.item);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(id));
        for (usize i = 0; i < slots.size(); ++i) {
            p = put_u8(p, static_cast<u8>(slots[i].slot | (i + 1 < slots.size() ? 0x80 : 0)));
            p = put_item(p, slots[i].item);
        }
        return p;
    }
};

// Attributes of a living entity: of each one named, its base and every modifier it has. The
// client puts them in the place of what it had (handleUpdateAttributes: setBaseValue,
// removeModifiers, addTransientModifier) - a modifier that is left out is gone there, and an
// entity that is not alive makes the client throw.
// ClientboundUpdateAttributesPacket.STREAM_CODEC: VAR_INT entity, then AttributeSnapshot as
// list(128): the attribute (holderRegistry: its id in minecraft:attribute), DOUBLE base, and a
// collection of (Identifier id, DOUBLE amount, the operation's id as a VarInt).
struct UpdateAttributes {
    static constexpr u32 kId = ids::play::cb::kUpdateAttributes;
    i32 id;
    u32 count;                    // snapshots in `entries`: at most 128
    std::span<const u8> entries;  // ...each a put_attribute, then its put_attribute_modifier's
    // (Exact: a packet about one attribute is under 126 bytes, and its frame's length one byte.)
    usize bound() const { return varint_size(static_cast<u32>(id)) + varint_size(count) + entries.size(); }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(p, static_cast<u32>(id)), count);
        return put_bytes(p, entries.data(), entries.size());
    }
};
inline constexpr usize kAttributeBound = kVarIntMaxBytes + 8 + kVarIntMaxBytes;
ALWAYS_INLINE u8* put_attribute(u8* p, u32 attribute, double base, u32 modifiers) {
    return put_varint(put_f64(put_varint(p, attribute), base), modifiers);
}
ALWAYS_INLINE usize attribute_modifier_bound(std::string_view id) { return str_bound(id) + 8 + 1; }
ALWAYS_INLINE u8* put_attribute_modifier(u8* p, std::string_view id, double amount, u32 operation) {
    return put_varint(put_f64(put_str(p, id), amount), operation);
}

// The collect animation: `item_id` flies into `collector_id`. The client then takes `amount` off
// its copy of the item entity and removes it once nothing is left (handleTakeItemEntity).
struct TakeItemEntity {
    static constexpr u32 kId = ids::play::cb::kTakeItemEntity;
    i32 item_id, collector_id;
    u32 amount;
    usize bound() const { return 15; }
    u8* encode(u8* p) const {
        return put_varint(put_varint(put_varint(p, static_cast<u32>(item_id)), static_cast<u32>(collector_id)), amount);
    }
};

// set_entity_link (ClientboundSetEntityLinkPacket): who is on a lead and who holds it - 0: nobody any more -, two ints.
struct SetEntityLink {
    static constexpr u32 kId = ids::play::cb::kSetEntityLink;
    i32 id, holder;
    usize bound() const { return 8; }
    u8* encode(u8* p) const { return put_be32(put_be32(p, static_cast<u32>(id)), static_cast<u32>(holder)); }
};

// 26.x: replaces `animate` for arm swings, and carries the animation (SwingAnimation: type, ticks).
struct SwingAnimation {
    static constexpr u32 kId = ids::play::cb::kSwingAnimation;
    static constexpr u32 kMainHand = 0, kOffHand = 1;  // InteractionHand
    i32 id;
    u32 hand;
    Swing swing;
    usize bound() const { return 5 + 1 + 1 + 5; }
    u8* encode(u8* p) const {
        return put_varint(put_varint(put_varint(put_varint(p, static_cast<u32>(id)), hand), swing.type), swing.ticks);
    }
};

struct EntityEvent {
    static constexpr u32 kId = ids::play::cb::kEntityEvent;
    static constexpr u8 kDeath = 3;  // EntityEvent.DEATH: it dies (LivingEntity.die)
    // EntityEvent.REDUCED_DEBUG_INFO, FULL_DEBUG_INFO: a client's own player, by the game rule reduced_debug_info
    static constexpr u8 kReducedDebugInfo = 22, kFullDebugInfo = 23;
    // LivingEntity.entityEventForEquipmentBreak: what was in that hand broke.
    static constexpr u8 kMainHandBreak = 47, kOffHandBreak = 48;
    static constexpr u8 kSwapHands = 55;           // LivingEntity.handleHandSwap: main and off hand traded places
    static constexpr u8 kProtectedFromDeath = 35;  // EntityEvent.PROTECTED_FROM_DEATH: a totem did its work
    static constexpr u8 kPoof = 60;                // EntityEvent.POOF: the cloud something that died leaves (tickDeath)
    static constexpr u8 kDrownParticles = 67;      // the bubbles of something that drowns
    i32 id;                                        // an int here, not a VarInt
    u8 event;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_u8(put_be32(p, static_cast<u32>(id)), event); }
};

// change_difficulty (ClientboundChangeDifficultyPacket): the world's difficulty (Difficulty.STREAM_CODEC:
// its id, a VarInt), and whether it is locked.
struct ChangeDifficulty {
    static constexpr u32 kId = ids::play::cb::kChangeDifficulty;
    u8 difficulty;
    bool locked = false;
    usize bound() const { return 5 + 1; }
    u8* encode(u8* p) const { return put_u8(put_varint(p, difficulty), locked); }
};

// cooldown (ClientboundCooldownPacket): what is of this cooldown group - as a rule an item's id, else what a stack's use_cooldown
// calls it - is not to be used for so many ticks; nought ends it.
struct Cooldown {
    static constexpr u32 kId = ids::play::cb::kCooldown;
    std::string_view group;
    u32 ticks;
    usize bound() const { return str_bound(group) + 5; }
    u8* encode(u8* p) const { return put_varint(put_str(p, group), ticks); }
};

// map_item_data (ClientboundMapItemDataPacket): what a map shows, to who carries it - its marks
// (MapDecoration: the kind as its id in map_decoration_type, where on the map in half pixels from
// the middle, which of sixteen ways it points, and a name, which nothing here gives one), and a
// rectangle of its colours (MapItemSavedData.MapPatch: a width of 0 is "none"; else the height,
// the corner, and the colours row by row behind their count). Either may be left out.
struct MapItemData {
    static constexpr u32 kId = ids::play::cb::kMapItemData;
    struct Decoration {
        u8 type;
        i8 x, y, rot;
        std::span<const u8> name = {};  // a network NBT tag; empty: none
    };
    u32 map;  // MapId
    u8 scale;
    bool locked;
    bool has_decorations;
    std::span<const Decoration> decorations;
    u8 width, height, start_x, start_y;  // the patch; width 0: no patch
    std::span<const u8> colors;          // width * height of them
    usize bound() const {
        usize names = 0;
        for (const Decoration& d : decorations) names += d.name.size();
        return 5 + 1 + 1 + 1 + 5 + decorations.size() * (5 + 3 + 1) + names + 4 + 5 + colors.size();
    }
    u8* encode(u8* p) const {
        p = put_varint(p, map);
        *p++ = scale;
        p = put_bool(p, locked);
        p = put_bool(p, has_decorations);
        if (has_decorations) {
            p = put_varint(p, static_cast<u32>(decorations.size()));
            for (const Decoration& d : decorations) {
                p = put_varint(p, d.type);
                *p++ = static_cast<u8>(d.x), *p++ = static_cast<u8>(d.y), *p++ = static_cast<u8>(d.rot);
                p = put_bool(p, !d.name.empty());  // Optional<Component>
                p = put_bytes(p, d.name.data(), d.name.size());
            }
        }
        *p++ = width;
        if (width == 0) return p;
        *p++ = height, *p++ = start_x, *p++ = start_y;
        p = put_varint(p, static_cast<u32>(colors.size()));
        return put_bytes(p, colors.data(), colors.size());
    }
};

// set_health (ClientboundSetHealthPacket): a player's own health and hunger. 26.x: the food is a VarInt.
struct SetHealth {
    static constexpr u32 kId = ids::play::cb::kSetHealth;
    float health;
    u32 food;
    float saturation;
    usize bound() const { return 4 + 5 + 4; }
    u8* encode(u8* p) const { return put_f32(put_varint(put_f32(p, health), food), saturation); }
};

// award_stats (ClientboundAwardStatsPacket): what a client that asked (REQUEST_STATS) has yet to be told of its player's
// statistics. A map (VarInt n x (key, value)): a Stat - its StatType by its id (minecraft:stat_type), then what it is of by its
// id in the registry of that type (a block, an item, an entity type, a minecraft:custom_stat) - and how much it is, a VarInt. In
// no particular order: vanilla's is that of a hash set.
struct AwardStats {
    static constexpr u32 kId = ids::play::cb::kAwardStats;
    struct Count {
        u32 type, value;
        i32 count;
    };
    std::span<const Count> counts;
    usize bound() const { return kVarIntMaxBytes + counts.size() * 3 * kVarIntMaxBytes; }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(counts.size()));
        for (const Count& c : counts) p = put_varint(put_varint(put_varint(p, c.type), c.value), static_cast<u32>(c.count));
        return p;
    }
};

// game_rule_values (ClientboundGameRuleValuesPacket): what the screen of the game rules shows an operator, who asked for it
// (client_command: kRequestGameRules). "ByteBufCodecs.map(HashMap::new, ResourceKey.streamCodec(Registries.GAME_RULE),
// STRING_UTF8)": each rule by its name, with the namespace, and what it is as a text. The screen has the rules it is told of.
struct GameRuleValues {
    static constexpr u32 kId = ids::play::cb::kGameRuleValues;
    struct Rule {
        std::string name, value;
    };
    std::span<const Rule> rules;
    usize bound() const {
        usize n = kVarIntMaxBytes;
        for (const Rule& r : rules) n += str_bound(r.name) + str_bound(r.value);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(rules.size()));
        for (const Rule& r : rules) p = put_str(put_str(p, r.name), r.value);
        return p;
    }
};

// set_experience (ClientboundSetExperiencePacket): a player's own experience - how far into its
// level (the bar), its level, all it has (which a client shows nowhere). On the wire in that
// order: "writeFloat(experienceProgress); writeVarInt(experienceLevel); writeVarInt(totalExperience)" -
// not the order of the class's fields and of its constructor, which have the total before the level.
struct SetExperience {
    static constexpr u32 kId = ids::play::cb::kSetExperience;
    float progress;
    i32 total, level;
    usize bound() const { return 4 + 5 + 5; }
    u8* encode(u8* p) const {
        return put_varint(put_varint(put_f32(p, progress), static_cast<u32>(level)), static_cast<u32>(total));
    }
};

// update_mob_effect (ClientboundUpdateMobEffectPacket): an effect of an entity as it is now - sent
// to the entity's own client (and to whoever rides it): nobody else is told what effects an
// entity has, only what its data shows of them. The effect by its id in minecraft:mob_effect
// (holderRegistry: no + 1); the duration in ticks, -1 for one that lasts for ever.
struct UpdateMobEffect {
    static constexpr u32 kId = ids::play::cb::kUpdateMobEffect;
    static constexpr u8 kAmbient = 1, kVisible = 2, kShowIcon = 4;  // MobEffectInstance's: isAmbient, isVisible, showIcon
    static constexpr u8 kBlend = 8;  // "shouldBlend": it is new to the entity - a client fades it in
    i32 id;
    u32 effect;
    u32 amplifier;
    i32 duration;
    u8 flags;
    usize bound() const { return 5 + 5 + 5 + 5 + 1; }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(put_varint(p, static_cast<u32>(id)), effect), amplifier);
        return put_u8(put_varint(p, static_cast<u32>(duration)), flags);
    }
};

// remove_mob_effect (ClientboundRemoveMobEffectPacket)
struct RemoveMobEffect {
    static constexpr u32 kId = ids::play::cb::kRemoveMobEffect;
    i32 id;
    u32 effect;
    usize bound() const { return 5 + 5; }
    u8* encode(u8* p) const { return put_varint(put_varint(p, static_cast<u32>(id)), effect); }
};

// damage_event (ClientboundDamageEventPacket): an entity took a hit - what a client makes its
// red flash and its own hurt sound of. The damage type by its id in the registry clients were
// sent (holderRegistry: no + 1); who caused it and what hit, each an entity id + 1 (0: nobody);
// and where it came from, when it came from a place and no entity (DamageSource.sourcePositionRaw).
struct DamageEvent {
    static constexpr u32 kId = ids::play::cb::kDamageEvent;
    i32 id;
    u32 type;
    i32 cause = -1, direct = -1;  // entity ids, -1 for none
    bool has_position = false;
    double x = 0, y = 0, z = 0;
    usize bound() const { return 4 * 5 + 1 + 24; }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(p, static_cast<u32>(id)), type);
        p = put_varint(put_varint(p, static_cast<u32>(cause + 1)), static_cast<u32>(direct + 1));
        p = put_bool(p, has_position);
        return has_position ? put_f64(put_f64(put_f64(p, x), y), z) : p;
    }
};

// hurt_animation (ClientboundHurtAnimationPacket): a blow threw the player back - the way its
// view tilts, in degrees from where it looks.
struct HurtAnimation {
    static constexpr u32 kId = ids::play::cb::kHurtAnimation;
    i32 id;
    float yaw;
    usize bound() const { return 5 + 4; }
    u8* encode(u8* p) const { return put_f32(put_varint(p, static_cast<u32>(id)), yaw); }
};

// animate (ClientboundAnimatePacket): an entity does something a client only shows - of the
// actions left in 26.x (the arm's swing went to swing_animation) the two a hit sends: the stars of
// a critical hit, and those of a hit by an enchanted weapon.
struct Animate {
    static constexpr u32 kId = ids::play::cb::kAnimate;
    enum : u8 { kWakeUp = 0, kCriticalHit = 1, kMagicCriticalHit = 2 };  // 26.x: 1 and 2 (were 4 and 5)
    i32 id;
    u8 action;
    usize bound() const { return 5 + 1; }
    u8* encode(u8* p) const { return put_u8(put_varint(p, static_cast<u32>(id)), action); }
};

// level_particles (ClientboundLevelParticlesPacket): `count` particles about a place - or, with a
// count of 0, one whose velocity is the "distances" times the speeds. 26.x: the particle comes
// first, the speed is three (xMaxSpeed, yMaxSpeed, zMaxSpeed), the count is a VarInt (was an int),
// and a RandomizationType ends it.
struct LevelParticles {
    static constexpr u32 kId = ids::play::cb::kLevelParticles;
    u32 particle;  // particle_type id: of one without options, or with those of an item, of a block, of a trail, of a
                   // vibration or of a spell, which are below (one of any type comes ready-made: `made`)
    bool override_limiter = false, always_show = false;
    double x, y, z;
    float dx, dy, dz;
    float speed_x, speed_y, speed_z;
    i32 count;
    static constexpr u32 kAlternativeWithSpeed = 2;
    u32 randomization = 0;  // RandomizationType: DEFAULT, ALTERNATIVE, ALTERNATIVE_WITH_SPEED
    // ItemParticleOption (ITEM: its crumbs), behind the particle: an ItemStackTemplate - the item, how many (1), a
    // patch of nothing. 0, which is air: the particle has no such option.
    u32 item = 0;
    // BlockParticleOption (BLOCK: its chips), in the same place: the state's id - of which 0, air, is one like any other.
    static constexpr u32 kNoBlock = ~0u;
    u32 block = kNoBlock;
    // TrailParticleOption (TRAIL), in the same place: where it flies to (Vec3.STREAM_CODEC: three doubles), its colour (an
    // int, 0xRRGGBB) and in how many ticks (a VarInt).
    struct Trail {
        double x, y, z;
        i32 color;
        u32 duration;
    };
    const Trail* trail = nullptr;
    // VibrationParticleOption (VIBRATION), in the same place: where it goes - a PositionSource: its type in
    // minecraft:position_source_type, `block` (0) or `entity` (1), and that type's own, a block's position as a long, an entity's
    // id (a VarInt) and how far over its feet (a float) - and in how many ticks it is there (a VarInt).
    struct Vibration {
        i32 x, y, z;
        u32 ticks;
        i32 entity = -1;  // EntityPositionSource: of whom - then the block is not told; -1: a BlockPositionSource
        float up = 0;     // ...yOffset
    };
    const Vibration* vibration = nullptr;
    // SpellParticleOption (EFFECT, INSTANT_EFFECT), in the same place: its colour (an int, -1: white) and its power (a float).
    struct Spell {
        i32 color;
        float power;
    };
    const Spell* spell = nullptr;
    // ...or the particle whole, its type and whatever options it has, as ParticleTypes.STREAM_CODEC has them (server::Particle::
    // wire): in place of all of the above. Empty: there is none.
    std::span<const u8> made = {};
    usize bound() const { return 5 + 8 + 5 + (24 + 4 + 5) + (1 + 9 + 5) + 8 + 2 + 24 + 24 + 5 + 5 + made.size(); }
    u8* encode(u8* p) const {
        p = made.empty() ? put_varint(p, particle) : put_bytes(p, made.data(), made.size());
        if (item != 0) p = put_varint(put_varint(put_varint(put_varint(p, item), 1), 0), 0);
        if (block != kNoBlock) p = put_varint(p, block);
        if (trail)
            p = put_varint(put_be32(put_f64(put_f64(put_f64(p, trail->x), trail->y), trail->z), static_cast<u32>(trail->color)),
                           trail->duration);
        if (vibration) {
            if (vibration->entity >= 0)
                p = put_f32(put_varint(put_varint(p, 1), static_cast<u32>(vibration->entity)), vibration->up);
            else
                p = put_be64(put_varint(p, 0), pack_block_pos(vibration->x, vibration->y, vibration->z));
            p = put_varint(p, vibration->ticks);
        }
        if (spell) p = put_f32(put_be32(p, static_cast<u32>(spell->color)), spell->power);
        p = put_bool(put_bool(p, override_limiter), always_show);
        p = put_f64(put_f64(put_f64(p, x), y), z);
        p = put_f32(put_f32(put_f32(p, dx), dy), dz);
        p = put_f32(put_f32(put_f32(p, speed_x), speed_y), speed_z);
        return put_varint(put_varint(p, static_cast<u32>(count)), randomization);
    }
};

// What a command puts on a client's screen. A text is a component's tag, ready-made (TRUSTED_STREAM_CODEC).
//
// set_title_text, set_subtitle_text, set_action_bar_text (ClientboundSetTitleTextPacket and its two likes): the line in the
// middle of the screen - which shows it, and the one under it, that was said before - and the one over the hotbar.
template <u32 Id>
struct ScreenText {
    static constexpr u32 kId = Id;
    std::span<const u8> text;
    usize bound() const { return text.size(); }
    u8* encode(u8* p) const { return put_bytes(p, text.data(), text.size()); }
};
using SetTitleText = ScreenText<ids::play::cb::kSetTitleText>;
using SetSubtitleText = ScreenText<ids::play::cb::kSetSubtitleText>;
using SetActionBarText = ScreenText<ids::play::cb::kSetActionBarText>;
// set_titles_animation (ClientboundSetTitlesAnimationPacket): for how many ticks a title comes, stays and goes - three ints.
struct SetTitlesAnimation {
    static constexpr u32 kId = ids::play::cb::kSetTitlesAnimation;
    i32 fade_in, stay, fade_out;
    usize bound() const { return 12; }
    u8* encode(u8* p) const {
        return put_be32(put_be32(put_be32(p, static_cast<u32>(fade_in)), static_cast<u32>(stay)), static_cast<u32>(fade_out));
    }
};
// clear_titles (ClientboundClearTitlesPacket): no title any more - and those times are what they were at first.
struct ClearTitles {
    static constexpr u32 kId = ids::play::cb::kClearTitles;
    bool reset_times;
    usize bound() const { return 1; }
    u8* encode(u8* p) const { return put_bool(p, reset_times); }
};
// post_effects (ClientboundPostEffectsPacket, 26.3): the shaders its picture goes through, by their names in its resource
// packs, all of them each time: a count, identifiers.
struct PostEffects {
    static constexpr u32 kId = ids::play::cb::kPostEffects;
    std::span<const std::string> effects;
    usize bound() const {
        usize n = kVarIntMaxBytes;
        for (const std::string& e : effects) n += str_bound(e);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(effects.size()));
        for (const std::string& e : effects) p = put_str(p, e);
        return p;
    }
};
// show_dialog (ClientboundShowDialogPacket): a Holder<Dialog> - an id of minecraft:dialog + 1, or 0 and one written out, its
// tag as item::inline_dialog_from_nbt makes it.
struct ShowDialog {
    static constexpr u32 kId = ids::play::cb::kShowDialog;
    u32 id = 0;
    std::span<const u8> written = {};  // empty: it is the registry's
    usize bound() const { return kVarIntMaxBytes + written.size(); }
    u8* encode(u8* p) const {
        return written.empty() ? put_varint(p, id + 1) : put_bytes(put_varint(p, 0), written.data(), written.size());
    }
};
// clear_dialog (ClientboundClearDialogPacket): nothing in it.
struct ClearDialog {
    static constexpr u32 kId = ids::play::cb::kClearDialog;
    usize bound() const { return 0; }
    u8* encode(u8* p) const { return p; }
};

// player_combat_kill (ClientboundPlayerCombatKillPacket): the player died - its death screen,
// with the message on it (a text component's tag, TRUSTED_STREAM_CODEC).
struct PlayerCombatKill {
    static constexpr u32 kId = ids::play::cb::kPlayerCombatKill;
    i32 id;
    std::span<const u8> message;
    usize bound() const { return 5 + message.size(); }
    u8* encode(u8* p) const { return put_bytes(put_varint(p, static_cast<u32>(id)), message.data(), message.size()); }
};
// player_combat_enter / player_combat_end: something alive began to hurt the player; that is
// over, after so many ticks (CombatTracker). No client does anything with either.
struct PlayerCombatEnter {
    static constexpr u32 kId = ids::play::cb::kPlayerCombatEnter;
    usize bound() const { return 0; }
    u8* encode(u8* p) const { return p; }
};
struct PlayerCombatEnd {
    static constexpr u32 kId = ids::play::cb::kPlayerCombatEnd;
    u32 duration;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, duration); }
};

// respawn (ClientboundRespawnPacket): the client makes its level and its player anew.
// CommonPlayerSpawnInfo as in `login`, with where the player died last (GlobalPos: the
// dimension, a BlockPos), then what it keeps of the player it was (KEEP_ATTRIBUTE_MODIFIERS 1,
// KEEP_ENTITY_DATA 2; a death keeps nothing).
struct Respawn {
    static constexpr u32 kId = ids::play::cb::kRespawn;
    u32 dimension_type;
    std::string_view dimension;
    u8 game_mode;
    i8 previous_game_mode;  // -1 = none
    bool is_flat;
    bool has_death = false;  // lastDeathLocation
    std::string_view death_dimension;
    BlockPos death_pos{};
    u32 portal_cooldown;
    u32 sea_level;
    u8 data_to_keep;
    usize bound() const { return 48 + str_bound(dimension) + str_bound(death_dimension); }
    u8* encode(u8* p) const {
        p = put_varint(p, dimension_type);
        p = put_str(p, dimension);
        p = put_varint(p, game_mode);
        p = put_varint(p, static_cast<u32>(previous_game_mode + 1));
        p = put_bool(p, is_flat);
        p = put_bool(p, has_death);
        if (has_death) p = put_be64(put_str(p, death_dimension), pack_block_pos(death_pos.x, death_pos.y, death_pos.z));
        p = put_varint(p, portal_cooldown);
        p = put_varint(p, sea_level);
        return put_u8(p, data_to_keep);
    }
};

// A sound at a place, by its number (proto/sounds.hpp: of the registry, or one that a data pack has written out).
struct Sound {
    static constexpr u32 kId = ids::play::cb::kSound;
    static constexpr u32 kSourceBlocks = 4, kSourceHostile = 5, kSourceNeutral = 6, kSourcePlayers = 7;  // SoundSource ordinals
    static constexpr u32 kSourceRecords = 2, kSourceAmbient = 8;
    u32 sound;
    u32 source;
    double x, y, z;  // sent as (int)(v * 8.0)
    float volume, pitch;
    u64 seed;
    usize bound() const { return sound_bound(sound) + 1 + 12 + 8 + 8; }
    u8* encode(u8* p) const {
        p = put_varint(put_sound(p, sound), source);
        p = put_be32(p, static_cast<u32>(java_int(x * 8.0)));
        p = put_be32(p, static_cast<u32>(java_int(y * 8.0)));
        p = put_be32(p, static_cast<u32>(java_int(z * 8.0)));
        return put_be64(put_f32(put_f32(p, volume), pitch), seed);
    }
};

// A sound that goes where an entity goes (ClientboundSoundEntityPacket: the holder, the source, the entity's id,
// volume, pitch, seed). A client plays nothing for an entity it has not been told of.
struct SoundEntity {
    static constexpr u32 kId = ids::play::cb::kSoundEntity;
    u32 sound;
    u32 source;  // SoundSource ordinal
    u32 entity;
    float volume, pitch;
    u64 seed;
    usize bound() const { return sound_bound(sound) + 1 + 5 + 8 + 8; }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(put_sound(p, sound), source), entity);
        return put_be64(put_f32(put_f32(p, volume), pitch), seed);
    }
};

// Somebody on the locator bar (ClientboundTrackedWaypointPacket): what is to be done about it - Operation, an id -, and the
// waypoint, as TrackedWaypoint.write has it: whose it is (an Either: true and a UUID; behind false would be a name, which nobody
// is told by here), its icon (the style's identifier; optional, a colour of three bytes: red, green, blue), of which kind it is
// (an enum) and what that kind says - a block, three VarInts; a chunk, two; the way there, an angle in radians, a float; nothing.
struct TrackedWaypoint {
    static constexpr u32 kId = ids::play::cb::kWaypoint;
    enum Operation : u8 { kTrack, kUntrack, kUpdate };
    enum Kind : u8 { kEmpty, kBlock, kChunk, kAzimuth };  // TrackedWaypoint.Type
    Operation operation;
    Uuid who;
    std::string_view style;
    bool has_color;
    u32 color;  // 0xRRGGBB, whatever is above that
    Kind kind;
    i32 x = 0, y = 0, z = 0;  // kBlock; of kChunk x and z, a chunk's
    float angle = 0;          // kAzimuth
    usize bound() const { return 1 + 1 + 16 + str_bound(style) + 1 + 3 + 1 + 3 * kVarIntMaxBytes; }
    u8* encode(u8* p) const {
        p = put_u8(put_u8(p, operation), 1);
        p = put_str(put_uuid(p, who), style);
        p = put_u8(p, has_color ? 1 : 0);
        if (has_color)
            for (const u32 shift : {16u, 8u, 0u}) p = put_u8(p, static_cast<u8>(color >> shift));
        p = put_u8(p, kind);
        switch (kind) {
            case kEmpty: return p;
            case kBlock:
                p = put_varint(put_varint(p, static_cast<u32>(x)), static_cast<u32>(y));
                return put_varint(p, static_cast<u32>(z));
            case kChunk: return put_varint(put_varint(p, static_cast<u32>(x)), static_cast<u32>(z));
            case kAzimuth: return put_f32(p, angle);
        }
        return p;
    }
};

// A sound that is named, not looked up (Holder.direct of a SoundEvent: createVariableRangeEvent is what
// /playsound sends, whatever the name; a component may write one out): holder id 0, then the event itself -
// its identifier, and its range where it has one of its own.
struct SoundByName {
    static constexpr u32 kId = ids::play::cb::kSound;
    std::string_view sound;  // "minecraft:block.note_block.harp"
    u32 source;              // SoundSource ordinal
    double x, y, z;
    float volume, pitch;
    u64 seed;
    bool fixed = false;  // SoundEvent.fixedRange: `range`
    float range = 0.0f;
    usize bound() const { return 1 + str_bound(sound) + 5 + 5 + 12 + 8 + 8; }
    u8* encode(u8* p) const {
        p = put_bool(put_str(put_varint(p, 0), sound), fixed);
        if (fixed) p = put_f32(p, range);
        p = put_varint(p, source);
        p = put_be32(p, static_cast<u32>(java_int(x * 8.0)));
        p = put_be32(p, static_cast<u32>(java_int(y * 8.0)));
        p = put_be32(p, static_cast<u32>(java_int(z * 8.0)));
        return put_be64(put_f32(put_f32(p, volume), pitch), seed);
    }
};

// ClientboundStopSoundPacket: a byte saying what follows - bit 0 a source, bit 1 a sound.
struct StopSound {
    static constexpr u32 kId = ids::play::cb::kStopSound;
    static constexpr u32 kAnySource = ~0u;
    u32 source = kAnySource;  // SoundSource ordinal
    std::string_view sound;   // empty: every sound
    usize bound() const { return 1 + 5 + str_bound(sound); }
    u8* encode(u8* p) const {
        p = put_u8(p, static_cast<u8>((source != kAnySource ? 1 : 0) | (sound.empty() ? 0 : 2)));
        if (source != kAnySource) p = put_varint(p, source);
        return sound.empty() ? p : put_str(p, sound);
    }
};

// ---------------------------------------------------------------- inventory
// A menu is a numbered list of slots; container id 0 is the player's own inventory (InventoryMenu,
// 46 slots). `state_id` counts what the server has sent about the menu; clicks echo it back.

struct ContainerSetContent {
    static constexpr u32 kId = ids::play::cb::kContainerSetContent;
    u32 container_id;
    u32 state_id;
    std::span<const ItemView> items;
    ItemView carried;  // on the cursor
    usize bound() const {
        usize n = 5 + 5 + 5 + item_bound(carried);
        for (const auto& i : items) n += item_bound(i);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(p, container_id), state_id);
        p = put_varint(p, static_cast<u32>(items.size()));
        for (const auto& i : items) p = put_item(p, i);
        return put_item(p, carried);
    }
};
struct ContainerSetSlot {
    static constexpr u32 kId = ids::play::cb::kContainerSetSlot;
    u32 container_id;
    u32 state_id;
    i16 slot;
    ItemView item;
    usize bound() const { return 5 + 5 + 2 + item_bound(item); }
    u8* encode(u8* p) const {
        p = put_varint(put_varint(p, container_id), state_id);
        return put_item(put_be16(p, static_cast<u16>(slot)), item);
    }
};
struct SetCursorItem {
    static constexpr u32 kId = ids::play::cb::kSetCursorItem;
    ItemView item;
    usize bound() const { return item_bound(item); }
    u8* encode(u8* p) const { return put_item(p, item); }
};
// One slot of the player's inventory, by Inventory index (0..8 hotbar, 9..35 the rest, 36..39
// feet to head, 40 off hand) - not by menu slot.
struct SetPlayerInventory {
    static constexpr u32 kId = ids::play::cb::kSetPlayerInventory;
    u32 slot;
    ItemView item;
    usize bound() const { return 5 + item_bound(item); }
    u8* encode(u8* p) const { return put_item(put_varint(p, slot), item); }
};
struct SetHeldSlot {
    static constexpr u32 kId = ids::play::cb::kSetHeldSlot;
    u32 slot;  // hotbar index
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, slot); }
};

// A menu other than the player's own opens: its id (1..100, counted by the player), its type
// (the menu registry) and the title - a text component, as the tag vanilla writes for it.
struct OpenScreen {
    static constexpr u32 kId = ids::play::cb::kOpenScreen;
    u32 container_id;
    u32 type;
    std::span<const u8> title;  // a network NBT tag (text::transcode output)
    usize bound() const { return 5 + 5 + title.size(); }
    u8* encode(u8* p) const { return put_bytes(put_varint(put_varint(p, container_id), type), title.data(), title.size()); }
};
// mount_screen_open (ClientboundMountScreenOpenPacket): the screen of what one rides or feeds - a horse and its kin -, in the
// place of open_screen: how many columns of three its chest has, and whose it is, by an int of four bytes. A client that
// knows no such entity, or one that is none of these, opens nothing (handleMountScreenOpen).
struct MountScreenOpen {
    static constexpr u32 kId = ids::play::cb::kMountScreenOpen;
    u32 container_id;
    u32 columns;
    i32 entity_id;
    usize bound() const { return 5 + 5 + 4; }
    u8* encode(u8* p) const { return put_be32(put_varint(put_varint(p, container_id), columns), static_cast<u32>(entity_id)); }
};
// merchant_offers (ClientboundMerchantOffersPacket): behind open_screen, what the menu of that id sells - MerchantOffers.
// STREAM_CODEC, ready-made (item::offers_to_wire): of each its first cost (an item's id, a count, exact components), what it
// gives (a stack), a bool and its second cost, whether it is sold out, and six fours of bytes: uses, maxUses, xp,
// specialPriceDiff, priceMultiplier (a float), demand - then how far the merchant is in its trade and its experience, two
// VarInts, whether that is shown, and whether what is sold out comes again.
struct MerchantOffers {
    static constexpr u32 kId = ids::play::cb::kMerchantOffers;
    u32 container_id;
    std::span<const u8> offers;
    i32 level, xp;
    bool show_progress, can_restock;
    usize bound() const { return 5 + offers.size() + 5 + 5 + 2; }
    u8* encode(u8* p) const {
        p = put_bytes(put_varint(p, container_id), offers.data(), offers.size());
        p = put_varint(put_varint(p, static_cast<u32>(level)), static_cast<u32>(xp));
        return put_u8(put_u8(p, show_progress ? 1 : 0), can_restock ? 1 : 0);
    }
};
// boss_event (ClientboundBossEventPacket): the bar's UUID, which of the six operations (OperationType's ordinal, a VarInt), and
// what that one says - AddOperation all of a bar: the name, the progress, the colour, the overlay, the properties. The name is
// a component's tag (ComponentSerialization.TRUSTED_STREAM_CODEC), the colour and the overlay are their enums' ordinals
// (BossEvent.BossBarColor, BossBarOverlay). A client that is told to change a bar it does not have throws
// (BossHealthOverlay: "events.get(id).setProgress(progress)"); one that is told to remove such a bar does nothing.
struct BossEvent {
    static constexpr u32 kId = ids::play::cb::kBossEvent;
    enum Operation : u8 { kAdd, kRemove, kProgress, kName, kStyle, kProperties };
    static constexpr u8 kDarken = 1, kMusic = 2, kFog = 4;  // encodeProperties: FLAG_DARKEN, FLAG_MUSIC, FLAG_FOG
    Uuid id;
    Operation operation;
    std::span<const u8> name;
    float progress = 0.0f;
    u8 color = 0, overlay = 0;
    u8 properties = 0;
    usize bound() const { return 16 + 5 + name.size() + 4 + 5 + 5 + 1; }
    u8* encode(u8* p) const {
        p = put_varint(put_uuid(p, id), operation);
        if (operation == kAdd || operation == kName) p = put_bytes(p, name.data(), name.size());
        if (operation == kAdd || operation == kProgress) p = put_f32(p, progress);
        if (operation == kAdd || operation == kStyle) p = put_varint(put_varint(p, color), overlay);
        if (operation == kAdd || operation == kProperties) p = put_u8(p, properties);
        return p;
    }
};
// ---- the scoreboard (docs/conventions/records.md, "The scoreboard")
// NumberFormat: how a number is shown. NumberFormatTypes.OPTIONAL_STREAM_CODEC: whether there is one, its type's id
// (minecraft:number_format_type), and what that keeps - a style's tag (Style.Serializer.TRUSTED_STREAM_CODEC), a component's.
struct NumberFormatView {
    enum Kind : u8 { kBlank, kStyled, kFixed, kNone };
    Kind kind = kNone;
    std::span<const u8> tag;
    usize bound() const { return 1 + 5 + tag.size(); }
    u8* encode(u8* p) const {
        if (kind == kNone) return put_u8(p, 0);
        p = put_varint(put_u8(p, 1), kind);
        return kind == kBlank ? p : put_bytes(p, tag.data(), tag.size());
    }
};
// ClientboundSetObjectivePacket: an objective is there, is no more, is shown otherwise.
struct SetObjective {
    static constexpr u32 kId = ids::play::cb::kSetObjective;
    enum Method : u8 { kAdd, kRemove, kChange };
    std::string_view name;
    Method method;
    std::span<const u8> title;
    bool hearts = false;  // ObjectiveCriteria.RenderType: INTEGER, HEARTS
    NumberFormatView format;
    usize bound() const { return str_bound(name) + 1 + title.size() + 5 + format.bound(); }
    u8* encode(u8* p) const {
        p = put_u8(put_str(p, name), method);
        if (method == kRemove) return p;
        return format.encode(put_varint(put_bytes(p, title.data(), title.size()), hearts));
    }
};
// ClientboundSetDisplayObjectivePacket: what is shown in a DisplaySlot; an empty name: nothing.
struct SetDisplayObjective {
    static constexpr u32 kId = ids::play::cb::kSetDisplayObjective;
    u32 slot;
    std::string_view objective;
    usize bound() const { return 5 + str_bound(objective); }
    u8* encode(u8* p) const { return put_str(put_varint(p, slot), objective); }
};
// ClientboundSetScorePacket. `display`: the name it is shown under, a component's tag; none: its owner's.
struct SetScore {
    static constexpr u32 kId = ids::play::cb::kSetScore;
    std::string_view owner, objective;
    i32 score;
    std::span<const u8> display;
    NumberFormatView format;
    usize bound() const { return str_bound(owner) + str_bound(objective) + 5 + 1 + display.size() + format.bound(); }
    u8* encode(u8* p) const {
        p = put_varint(put_str(put_str(p, owner), objective), static_cast<u32>(score));
        p = put_u8(p, !display.empty());
        return format.encode(put_bytes(p, display.data(), display.size()));
    }
};
// ClientboundResetScorePacket: an owner's score of an objective is gone - or, without one, all of its scores.
struct ResetScore {
    static constexpr u32 kId = ids::play::cb::kResetScore;
    std::string_view owner;
    bool has_objective = false;
    std::string_view objective;
    usize bound() const { return str_bound(owner) + 1 + str_bound(objective); }
    u8* encode(u8* p) const {
        p = put_u8(put_str(p, owner), has_objective);
        return has_objective ? put_str(p, objective) : p;
    }
};
// ClientboundSetPlayerTeamPacket: a team is made (with who is of it), is no more, is another; somebody joins it, leaves it.
struct SetPlayerTeam {
    static constexpr u32 kId = ids::play::cb::kSetPlayerTeam;
    enum Method : u8 { kAdd, kRemove, kChange, kJoin, kLeave };
    static constexpr u8 kFriendlyFire = 1, kSeeInvisibles = 2;  // PlayerTeam.packOptions
    static constexpr u8 kNoColor = 0xFF;
    std::string_view name;
    Method method;
    std::span<const u8> title, prefix, suffix;  // Parameters, of kAdd and kChange: components' tags...
    u8 name_tags = 0, collision = 0;            // ...Team.Visibility, Team.CollisionRule, by id
    u8 color = kNoColor;                        // ...Optional<TeamColor>
    u8 options = 0;
    std::span<const std::string_view> players;  // of kAdd, kJoin, kLeave
    usize bound() const {
        usize n = str_bound(name) + 1 + title.size() + prefix.size() + suffix.size() + 5 + 5 + 1 + 5 + 1 + 5;
        for (const std::string_view p : players) n += str_bound(p);
        return n;
    }
    u8* encode(u8* p) const {
        p = put_u8(put_str(p, name), method);
        if (method == kAdd || method == kChange) {
            p = put_bytes(p, title.data(), title.size());
            p = put_bytes(p, prefix.data(), prefix.size());
            p = put_bytes(p, suffix.data(), suffix.size());
            p = put_varint(put_varint(p, name_tags), collision);
            p = put_u8(p, color != kNoColor);
            if (color != kNoColor) p = put_varint(p, color);
            p = put_u8(p, options);
        }
        if (method == kRemove || method == kChange) return p;
        p = put_varint(p, static_cast<u32>(players.size()));
        for (const std::string_view who : players) p = put_str(p, who);
        return p;
    }
};

// One of a menu's numbers (ContainerData): for a furnace, how long the fire still burns and how
// far the cooking is. Both the index and the value are shorts.
struct ContainerSetData {
    static constexpr u32 kId = ids::play::cb::kContainerSetData;
    u32 container_id;
    i16 id, value;
    usize bound() const { return 5 + 4; }
    u8* encode(u8* p) const {
        return put_be16(put_be16(put_varint(p, container_id), static_cast<u16>(id)), static_cast<u16>(value));
    }
};
// The server closes the menu the client has open (ServerPlayer.closeContainer).
struct ContainerClose {
    static constexpr u32 kId = ids::play::cb::kContainerClose;
    u32 container_id;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, container_id); }
};

// ---------------------------------------------------------------- the recipe book
// ClientboundRecipeBookAddPacket: what its book shows from now on - and nothing else, with `replace`. An entry is the bytes of a
// RecipeDisplayEntry, which are the same for everybody (server/records/recipe_book.cpp has them), and a byte of two flags.
struct RecipeBookAdd {
    static constexpr u32 kId = ids::play::cb::kRecipeBookAdd;
    static constexpr u8 kNotification = 1;  // a toast says that it was unlocked
    static constexpr u8 kHighlight = 2;     // it is shown as new, until its client has looked at it
    struct Entry {
        std::span<const u8> display;
        u8 flags;
    };
    std::span<const Entry> entries;
    bool replace;
    usize bound() const {
        usize n = kVarIntMaxBytes + 1;
        for (const Entry& e : entries) n += e.display.size() + 1;
        return n;
    }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(entries.size()));
        for (const Entry& e : entries) p = put_u8(put_bytes(p, e.display.data(), e.display.size()), e.flags);
        return put_bool(p, replace);
    }
};
// ClientboundRecipeBookRemovePacket: the displays (RecipeDisplayId) that are no longer in it.
struct RecipeBookRemove {
    static constexpr u32 kId = ids::play::cb::kRecipeBookRemove;
    std::span<const u32> displays;
    usize bound() const { return kVarIntMaxBytes * (1 + displays.size()); }
    u8* encode(u8* p) const {
        p = put_varint(p, static_cast<u32>(displays.size()));
        for (const u32 d : displays) p = put_varint(p, d);
        return p;
    }
};
// ClientboundRecipeBookSettingsPacket (RecipeBookSettings.STREAM_CODEC): of a crafting grid's book, a furnace's, a blast
// furnace's and a smoker's whether it is open, and whether it shows only what can be made. `bits`: two for each, in that order.
struct RecipeBookSettings {
    static constexpr u32 kId = ids::play::cb::kRecipeBookSettings;
    u8 bits;
    usize bound() const { return 8; }
    u8* encode(u8* p) const {
        for (u32 k = 0; k < 8; ++k) p = put_bool(p, bits >> k & 1);
        return p;
    }
};
// ClientboundPlaceGhostRecipePacket: what would have to lie in the grid of that menu; a RecipeDisplay's bytes.
struct PlaceGhostRecipe {
    static constexpr u32 kId = ids::play::cb::kPlaceGhostRecipe;
    u32 container_id;
    std::span<const u8> display;
    usize bound() const { return kVarIntMaxBytes + display.size(); }
    u8* encode(u8* p) const { return put_bytes(put_varint(p, container_id), display.data(), display.size()); }
};

// ---------------------------------------------------------------- the world
// Level.blockEvent: two bytes for the block at a position, whose meaning is the block's own
// (a chest: 1, the number of players that have it open - its lid). The block is named by its
// id in the block registry, not by a state.
struct BlockEvent {
    static constexpr u32 kId = ids::play::cb::kBlockEvent;
    i32 x, y, z;
    u8 b0, b1;
    u32 block;
    usize bound() const { return 8 + 2 + 5; }
    u8* encode(u8* p) const { return put_varint(put_u8(put_u8(put_be64(p, pack_block_pos(x, y, z)), b0), b1), block); }
};

// Level.levelEvent: something to see or hear at a block (LevelEvent: 2001 is a block breaking -
// its particles and its sound, `data` the state that broke). ClientboundLevelEventPacket: an int,
// the position, an int, and whether it is heard everywhere (globalEvent).
struct LevelEvent {
    static constexpr u32 kId = ids::play::cb::kLevelEvent;
    u32 type;
    i32 x, y, z;
    i32 data;
    bool global;
    usize bound() const { return 4 + 8 + 4 + 1; }
    u8* encode(u8* p) const {
        return put_bool(put_be32(put_be64(put_be32(p, type), pack_block_pos(x, y, z)), static_cast<u32>(data)), global);
    }
};
// ClientboundBlockDestructionPacket: the cracks on a block somebody is mining. `id` is the miner's
// entity id - a client keeps one block's cracks a miner - and `progress` the stage, 0..9: anything
// else takes the cracks away (the server sends -1, which is 255 as the byte it travels as).
struct BlockDestruction {
    static constexpr u32 kId = ids::play::cb::kBlockDestruction;
    static constexpr i32 kNone = -1;
    i32 id;
    i32 x, y, z;
    i32 progress;  // writeByte: its low eight bits
    usize bound() const { return 5 + 8 + 1; }
    u8* encode(u8* p) const {
        return put_u8(put_be64(put_varint(p, static_cast<u32>(id)), pack_block_pos(x, y, z)), static_cast<u8>(progress));
    }
};
// ClientboundBlockEntityDataPacket: the position, the block entity's type, and its update tag
// (BlockEntity.getUpdateTag) as a tag in the network form - what a sign reads now.
struct BlockEntityData {
    static constexpr u32 kId = ids::play::cb::kBlockEntityData;
    i32 x, y, z;
    u32 type;                 // block_entity_type id
    std::span<const u8> tag;  // type byte and payload
    usize bound() const { return 8 + 5 + tag.size(); }
    u8* encode(u8* p) const { return put_bytes(put_varint(put_be64(p, pack_block_pos(x, y, z)), type), tag.data(), tag.size()); }
};
// ClientboundOpenSignEditorPacket: the sign, and the side to write on (SignTextSlot: 0 back, 1 front).
struct OpenSignEditor {
    static constexpr u32 kId = ids::play::cb::kOpenSignEditor;
    i32 x, y, z;
    bool front;
    usize bound() const { return 8 + 5; }
    u8* encode(u8* p) const { return put_varint(put_be64(p, pack_block_pos(x, y, z)), front ? 1u : 0u); }
};
// The written book in a hand opens (ServerPlayer.openItemGui): InteractionHand, 0 the main one, 1 the other.
struct OpenBook {
    static constexpr u32 kId = ids::play::cb::kOpenBook;
    u32 hand;
    usize bound() const { return 5; }
    u8* encode(u8* p) const { return put_varint(p, hand); }
};
// What a falling block sends to those who see it when it lands (26.x): the block it became,
// ahead of the chunk's own block update. The layout of block_update.
struct AddTransientBlock {
    static constexpr u32 kId = ids::play::cb::kAddTransientBlock;
    i32 x, y, z;
    u32 state;
    usize bound() const { return 8 + 5; }
    u8* encode(u8* p) const { return put_varint(put_be64(p, pack_block_pos(x, y, z)), state); }
};

// An explosion as a client shows it: the flash, the sound, the smoke. (The blocks arrive as block updates; what it throws the
// receiving player by is a packet of its own since 26.4, AddEntityMotion.)
struct ExplosionParticle {  // Weighted<ExplosionParticleInfo>: where the cloud's particles come from
    u32 particle;           // particle_type id; only particles without options of their own
    float scaling, speed;
    u32 weight;
    std::span<const u8> made = {};  // ...or the particle whole, with its options (LevelParticles::made)
};
struct Explode {
    static constexpr u32 kId = ids::play::cb::kExplode;
    double x, y, z;
    float radius;
    static constexpr u32 kNothing = ~0u;
    i32 block_count;          // how many blocks it took: an int
    u32 particle = kNothing;  // ParticleOptions of the explosion itself, by id; kNothing (and no `made`): it has none (26.4)
    // sound_event id, or the number of one that a data pack has written out (proto/sounds.hpp); kNothing: it is not heard (26.4:
    // "source != null && source.isSilent() ? Optional.empty() : Optional.ofNullable(explosionSound)" - a flag of its own before)
    u32 sound = kNothing;
    std::span<const ExplosionParticle> block_particles;
    std::span<const u8> made = {};  // `particle` whole, with its options
    usize bound() const {
        usize clouds = 0;
        for (const ExplosionParticle& b : block_particles) clouds += 5 + 8 + 5 + b.made.size();
        return 24 + 4 + 4 + 1 + 5 + made.size() + 1 + (sound == kNothing ? 0 : sound_bound(sound)) + 5 + clouds;
    }
    u8* encode(u8* p) const {
        p = put_f64(put_f64(put_f64(p, x), y), z);
        p = put_be32(put_f32(p, radius), static_cast<u32>(block_count));
        const bool seen = particle != kNothing || !made.empty(), heard = sound != kNothing;
        p = put_bool(p, seen);
        if (seen) p = made.empty() ? put_varint(p, particle) : put_bytes(p, made.data(), made.size());
        p = put_bool(p, heard);
        if (heard) p = put_sound(p, sound);
        p = put_varint(p, static_cast<u32>(block_particles.size()));
        for (const ExplosionParticle& b : block_particles)
            p = put_varint(
                put_f32(
                    put_f32(b.made.empty() ? put_varint(p, b.particle) : put_bytes(p, b.made.data(), b.made.size()), b.scaling),
                    b.speed),
                b.weight);
        return p;
    }
};

// ClientboundTestInstanceBlockStatus: what a test instance block's screen shows of the test it names
// (ComponentSerialization.STREAM_CODEC) and, asked, the size of its structure (Vec3i.STREAM_CODEC, optional: a bool,
// then three VarInts).
struct TestInstanceBlockStatus {
    static constexpr u32 kId = ids::play::cb::kTestInstanceBlockStatus;
    std::span<const u8> status;  // a text component's tag
    bool has_size = false;
    i32 size[3] = {0, 0, 0};
    usize bound() const { return status.size() + 1 + 3 * kVarIntMaxBytes; }
    u8* encode(u8* p) const {
        p = put_bool(put_bytes(p, status.data(), status.size()), has_size);
        if (has_size)
            for (const i32 v : size) p = put_varint(p, static_cast<u32>(v));
        return p;
    }
};

// ClientboundGameTestHighlightPosPacket (STREAM_CODEC: two of BlockPos.STREAM_CODEC, a long each): a block that is shown in its
// colour for a while (handleGameTestHighlightPos), with where it is in its test's structure.
struct GameTestHighlightPos {
    static constexpr u32 kId = ids::play::cb::kGameTestHighlightPos;
    BlockPos absolute{}, relative{};
    usize bound() const { return 16; }
    u8* encode(u8* p) const {
        p = put_be64(p, pack_block_pos(absolute.x, absolute.y, absolute.z));
        return put_be64(p, pack_block_pos(relative.x, relative.y, relative.z));
    }
};

// ClientboundSelectAdvancementsTabPacket: the root whose tree the advancements screen shows, or none (writeNullable: a bool, then
// the id). (update_advancements is UpdateAdvancements, server/records/advancements.hpp: what is in it is a table's.)
struct SelectAdvancementsTab {
    static constexpr u32 kId = ids::play::cb::kSelectAdvancementsTab;
    std::string_view tab;  // empty: none
    usize bound() const { return 1 + str_bound(tab); }
    u8* encode(u8* p) const {
        p = put_bool(p, !tab.empty());
        return tab.empty() ? p : put_str(p, tab);
    }
};

}  // namespace cb

// ============================================================================ serverbound
namespace sb {

struct Handshake {
    u32 protocol;
    std::string_view host;
    u16 port;
    u32 intent;  // 1 status, 2 login, 3 transfer
    // ClientIntentionPacket.MAX_HOST_LENGTH. (Properties may stand behind the host: server/login/intent.hpp.)
    static constexpr u32 kMostHost = 1024;
    static Handshake decode(Reader& r, u32 most_host = kMostHost) {
        Handshake h;
        h.protocol = r.varint();
        h.host = r.utf(most_host);
        h.port = r.be16();
        h.intent = r.varint();
        return h;
    }
};

struct LoginStart {
    std::string_view name;
    Uuid uuid;
    static LoginStart decode(Reader& r) {
        LoginStart s;
        s.name = r.utf(16);
        s.uuid = r.uuid();
        return s;
    }
};

// ServerboundKeyPacket. Whether the first is a key at all is crypto::read_public_key's to say; where it is none the packet does
// not decode.
struct LoginKey {
    std::span<const u8> public_key;  // as cb::LoginKey's
    std::span<const u8> signature;   // SessionKeys.computeIntegrityDigest: 32 bytes, with no length in front
    static LoginKey decode(Reader& r) {
        LoginKey k;
        k.public_key = r.byte_array(256 + 128);
        k.signature = r.bytes(32);
        return k;
    }
};

// ServerboundCustomQueryAnswerPacket: the number of the question, and - writeNullable - the answer, if it was understood.
struct CustomQueryAnswer {
    u32 question;
    bool understood;
    std::span<const u8> data;
    static CustomQueryAnswer decode(Reader& r) {
        CustomQueryAnswer a;
        a.question = r.varint();
        a.understood = r.boolean();
        a.data = r.bytes(r.remaining());
        return a;
    }
};

struct KnownPack {
    std::string_view ns, id, version;
};

// ServerboundResourcePackPacket: what became of a pack that a server asked its client to take - which, and an Action (readEnum).
struct ResourcePack {
    enum : u32 {
        kSuccessfullyLoaded,
        kDeclined,
        kFailedDownload,
        kAccepted,
        kDownloaded,
        kInvalidUrl,
        kFailedReload,
        kDiscarded,
        kActionCount
    };
    Uuid pack;
    u32 action;
    bool terminal() const { return action != kAccepted && action != kDownloaded; }  // Action.isTerminal
    static ResourcePack decode(Reader& r) {
        ResourcePack p;
        p.pack = r.uuid();
        p.action = r.varint();
        if (p.action >= kActionCount) r.ok = false;
        return p;
    }
};

struct ClientInformation {
    std::string_view language;
    i8 view_distance;
    u32 chat_visibility;
    bool chat_colors;
    u8 skin_parts;
    u32 main_hand;
    bool text_filtering;
    bool allows_listing;
    u32 particle_status;
    // ChatVisiblity.STREAM_CODEC (ByIdMap, WRAP): an id that is none of the three wraps around.
    static constexpr u8 kChatFull = 0, kChatSystem = 1, kChatHidden = 2;
    static u8 visibility(u32 id) { return static_cast<u8>(((static_cast<i32>(id) % 3) + 3) % 3); }
    static ClientInformation decode(Reader& r) {
        ClientInformation c;
        c.language = r.utf(16);
        c.view_distance = static_cast<i8>(r.u8v());
        c.chat_visibility = r.varint();
        c.chat_colors = r.boolean();
        c.skin_parts = r.u8v();
        c.main_hand = r.varint();
        c.text_filtering = r.boolean();
        c.allows_listing = r.boolean();
        c.particle_status = r.varint();
        return c;
    }
};

struct AcceptTeleportation {  // 26.x: echoes the position/rotation after the id
    u32 id;
    double x, y, z;
    float yaw, pitch;
    static AcceptTeleportation decode(Reader& r) {
        AcceptTeleportation a;
        a.id = r.varint();
        a.x = r.f64();
        a.y = r.f64();
        a.z = r.f64();
        a.yaw = r.f32();
        a.pitch = r.f32();
        return a;
    }
};

struct PlayerAction {
    // ServerboundPlayerActionPacket.Action ordinals. 26.x: CHANGE_DESTROY_DIRECTION is new and
    // shifts everything after it by one; STAB is new at the end. 26.4: CANCEL_USE_ITEM is new, in front of the last two.
    enum : u32 {
        kStartDestroyBlock,
        kChangeDestroyDirection,
        kAbortDestroyBlock,
        kStopDestroyBlock,
        kDropAllItems,
        kDropItem,
        kReleaseUseItem,
        kCancelUseItem,
        kSwapItemWithOffhand,
        kStab,
        kActionCount
    };
    u32 action;
    BlockPos pos;
    u32 direction;  // 0..5 = down, up, north, south, west, east
    i32 sequence;
    static PlayerAction decode(Reader& r) {
        PlayerAction a;
        a.action = r.varint();
        a.pos = unpack_block_pos(r.be64());
        a.direction = r.u8v() % 6u;  // Direction.from3DDataValue
        a.sequence = static_cast<i32>(r.varint());
        if (a.action >= kActionCount) r.ok = false;  // readEnum throws
        return a;
    }
};

struct UseItemOn {  // hand, BlockHitResult, sequence
    u32 hand;       // 0 main, 1 off
    BlockPos pos;
    u32 direction;
    float cursor_x, cursor_y, cursor_z;  // hit location relative to the block's corner
    bool inside;
    bool world_border_hit;
    i32 sequence;
    static UseItemOn decode(Reader& r) {
        UseItemOn u;
        const u32 hand = r.varint();
        u.hand = hand == 1 ? 1 : 0;  // ByIdMap ... OutOfBoundsStrategy.ZERO
        u.pos = unpack_block_pos(r.be64());
        const i32 dir = static_cast<i32>(r.varint());
        u.direction = static_cast<u32>(((dir % 6) + 6) % 6);  // Direction.STREAM_CODEC wraps
        u.cursor_x = r.f32();
        u.cursor_y = r.f32();
        u.cursor_z = r.f32();
        u.inside = r.boolean();
        u.world_border_hit = r.boolean();
        u.sequence = static_cast<i32>(r.varint());
        return u;
    }
};

struct UseItem {  // ServerboundUseItemPacket: hand, sequence, the player's rotation as the client has it
    u32 hand;     // 0 main, 1 off
    i32 sequence;
    float yaw, pitch;
    static UseItem decode(Reader& r) {
        UseItem u;
        u.hand = r.varint() == 1 ? 1 : 0;  // InteractionHand.STREAM_CODEC: ByIdMap ... OutOfBoundsStrategy.ZERO
        u.sequence = static_cast<i32>(r.varint());
        u.yaw = r.f32();
        u.pitch = r.f32();
        return u;
    }
};

// debug_subscription_request (ServerboundDebugSubscriptionRequestPacket): the set of minecraft:debug_subscription
// values a client wants to be told from now on - a count (at most 32: the codec's own limit) and their ids. As a
// bit an id here; `ok` false: more than the limit, or an id the registry has not (the decoder throws).
struct DebugSubscriptionRequest {
    u32 subscriptions = 0;
    bool ok = true;
    static DebugSubscriptionRequest decode(Reader& r, u32 registry_size) {
        DebugSubscriptionRequest out;
        const u32 n = r.varint();
        if (n > 32) {
            out.ok = false;
            return out;
        }
        for (u32 i = 0; i < n && r.ok; ++i) {
            const u32 id = r.varint();
            if (id >= registry_size || id >= 32)
                out.ok = false;
            else
                out.subscriptions |= 1u << id;
        }
        return out;
    }
};

// attack (ServerboundAttackPacket, new in 26.x - it was an action of `interact`): the left button
// on an entity. `punch` follows it.
struct Attack {
    i32 id;
    static Attack decode(Reader& r) { return {static_cast<i32>(r.varint())}; }
};

// interact (ServerboundInteractPacket): the right button on an entity - with which hand, where on
// the entity (from its position; Vec3.LP_STREAM_CODEC, LpVec3.read), and whether the player crouched.
// 26.x: one kind only, no action enum.
struct Interact {
    i32 id;
    u32 hand;
    double x = 0, y = 0, z = 0;
    bool secondary;
    static Interact decode(Reader& r) {
        Interact i;
        i.id = static_cast<i32>(r.varint());
        i.hand = r.varint() == 1 ? 1 : 0;  // InteractionHand.STREAM_CODEC: ByIdMap ... OutOfBoundsStrategy.ZERO
        const u64 lowest = r.u8v();
        if (lowest != 0) {
            const u64 middle = r.u8v();
            const u64 highest = r.be32();
            const u64 bits = highest << 16 | middle << 8 | lowest;
            u64 scale = lowest & 3;
            if (lowest & 4) scale |= static_cast<u64>(r.varint()) << 2;
            const auto unpack = [](u64 v) {
                const double f = static_cast<double>(v & 32767);
                return (f < 32766.0 ? f : 32766.0) * 2.0 / 32766.0 - 1.0;
            };
            i.x = unpack(bits >> 3) * static_cast<double>(scale);
            i.y = unpack(bits >> 18) * static_cast<double>(scale);
            i.z = unpack(bits >> 33) * static_cast<double>(scale);
        }
        i.secondary = r.boolean();
        return i;
    }
};

struct PickItemFromEntity {  // the middle click on an entity: its network id, and whether ctrl was held
    i32 id;
    bool include_data;
    static PickItemFromEntity decode(Reader& r) {
        PickItemFromEntity p;
        p.id = static_cast<i32>(r.varint());
        p.include_data = r.boolean();
        return p;
    }
};

struct SetCarriedItem {
    i16 slot;  // hotbar index 0..8
    static SetCarriedItem decode(Reader& r) { return {static_cast<i16>(r.be16())}; }
};

// The stack is ItemStack.OPTIONAL_UNTRUSTED_STREAM_CODEC, which only item::read_untrusted reads:
// this stops in front of it.
// ServerboundSignUpdatePacket: the sign, four lines of at most 384 characters each (no count: a
// fixedSizeList), and the side they were written on (SignTextSlot, an id that is 0 for anything
// but 1: ByIdMap ... ZERO, and 0 is the back).
struct SignUpdate {
    static constexpr u32 kLineChars = 384;
    BlockPos pos;
    std::string_view lines[4];
    bool front;
    static SignUpdate decode(Reader& r) {
        SignUpdate u;
        u.pos = unpack_block_pos(r.be64());
        for (std::string_view& line : u.lines) line = r.utf(kLineChars);
        u.front = r.varint() == 1;
        return u;
    }
};

struct SetCreativeModeSlot {
    i16 slot;  // menu slot; negative: drop the stack
    static SetCreativeModeSlot decode(Reader& r) { return {static_cast<i16>(r.be16())}; }
};

// HashedStack: what a client believes a slot holds after predicting its own click - item and
// count in full, each component as a CRC32C of its value (HashedPatchMap: item::matches_hashed
// reads it, and compares). The patch is left in the packet's bytes, which outlive its handling.
struct HashedStack {
    bool present = false;
    u32 item = 0;
    i32 count = 0;
    u32 components = 0;         // added + removed entries
    u32 highest_type = 0;       // the largest component type id among them
    const u8* patch = nullptr;  // HashedPatchMap.STREAM_CODEC: the map type -> hash, the set of removed types
    u32 patch_len = 0;
    static HashedStack decode(Reader& r) {
        HashedStack h;
        h.present = r.boolean();
        if (!h.present) return h;
        h.item = r.varint();
        h.count = static_cast<i32>(r.varint());
        h.patch = r.p;
        const u32 added = r.varint();  // map type -> int, at most 256
        if (added > 256) r.ok = false;
        for (u32 i = 0; i < added && r.ok; ++i) {
            h.highest_type = std::max(h.highest_type, r.varint());
            r.be32();
        }
        const u32 removed = r.varint();  // set of types, at most 256
        if (removed > 256) r.ok = false;
        for (u32 i = 0; i < removed && r.ok; ++i) h.highest_type = std::max(h.highest_type, r.varint());
        h.components = added + removed;
        h.patch_len = static_cast<u32>(r.p - h.patch);
        return h;
    }
};

struct ContainerClick {
    // ContainerInput ids.
    enum : u32 { kPickup, kQuickMove, kSwap, kClone, kThrow, kQuickCraft, kPickupAll, kInputCount };
    static constexpr u32 kMaxChanged = 128;
    u32 container_id;
    u32 state_id;
    i16 slot;  // -999: outside the window
    i8 button;
    u32 input;
    u32 changed_count;
    struct Changed {
        i16 slot;
        HashedStack stack;
    } changed[kMaxChanged];  // the slots the client's prediction touched, and what it left there
    HashedStack carried;
    static void decode(Reader& r, ContainerClick& c) {
        c.container_id = r.varint();
        c.state_id = r.varint();
        c.slot = static_cast<i16>(r.be16());
        c.button = static_cast<i8>(r.u8v());
        c.input = r.varint();
        if (c.input >= kInputCount) c.input = kPickup;  // ByIdMap ... OutOfBoundsStrategy.ZERO
        c.changed_count = r.varint();
        if (c.changed_count > kMaxChanged) {
            r.ok = false;
            c.changed_count = 0;
        }
        for (u32 i = 0; i < c.changed_count && r.ok; ++i) {
            c.changed[i].slot = static_cast<i16>(r.be16());
            c.changed[i].stack = HashedStack::decode(r);
        }
        c.carried = HashedStack::decode(r);
    }
};

struct ContainerClose {
    u32 container_id;
    static ContainerClose decode(Reader& r) { return {r.varint()}; }
};

// ServerboundRenameItemPacket: what the text field of an anvil's screen says (readUtf: 32767 characters at the
// most - AnvilMenu takes fifty).
struct RenameItem {
    static constexpr u32 kMaxChars = 32767;
    std::string_view name;
    static RenameItem decode(Reader& r) {
        RenameItem p;
        p.name = r.utf(kMaxChars);
        return p;
    }
};

// ServerboundEditBookPacket: the slot of the inventory the book is in (a VarInt), its pages - at most 100, of at most 1024
// characters - and a title of at most 32, if it was signed (Optional: a bool before it).
struct EditBook {
    static constexpr u32 kMaxPages = 100, kPageChars = 1024, kTitleChars = 32;
    i32 slot = 0;
    u32 pages = 0;
    std::string_view page[kMaxPages];
    bool has_title = false;
    std::string_view title;
    static EditBook decode(Reader& r) {
        EditBook p;
        p.slot = static_cast<i32>(r.varint());
        const u32 n = r.varint();
        if (n > kMaxPages) r.ok = false;  // ("ByteBufCodecs.list(100)": more, or fewer than none, and it does not decode)
        for (; r.ok && p.pages < n; ++p.pages) p.page[p.pages] = r.utf(kPageChars);
        p.has_title = r.boolean();
        if (p.has_title) p.title = r.utf(kTitleChars);
        return p;
    }
};

// ServerboundContainerButtonClickPacket: a button of the open menu - a stonecutter's recipe, a loom's pattern
// (ByteBufCodecs.CONTAINER_ID, VAR_INT).
struct ContainerButtonClick {
    u32 container_id;
    i32 button;
    static ContainerButtonClick decode(Reader& r) {
        ContainerButtonClick p;
        p.container_id = r.varint();
        p.button = static_cast<i32>(r.varint());
        return p;
    }
};

// ServerboundSelectBundleItemPacket: the slot of the open menu a bundle is in, and which of its stacks the wheel has picked
// (-1: none) - two VarInts, the first any int. "if (this.selectedItemIndex < 0 && this.selectedItemIndex != -1) throw new
// IllegalArgumentException(...)": another below nought does not decode.
struct BundleItemSelected {
    i32 slot, index;
    static BundleItemSelected decode(Reader& r) {
        BundleItemSelected p;
        p.slot = static_cast<i32>(r.varint());
        p.index = static_cast<i32>(r.varint());
        if (p.index < -1) r.ok = false;
        return p;
    }
};

// ServerboundPlaceRecipePacket: CONTAINER_ID, RecipeDisplayId (a VarInt), BOOL useMaxItems - a click in the recipe
// book.
struct PlaceRecipe {
    u32 container_id;
    u32 recipe;  // (any number: whose display it is, if anybody's, is asked of the table)
    bool use_max_items;
    static PlaceRecipe decode(Reader& r) {
        PlaceRecipe p;
        p.container_id = r.varint();
        p.recipe = r.varint();
        p.use_max_items = r.boolean();
        return p;
    }
};

// ServerboundRecipeBookChangeSettingsPacket: which book (RecipeBookType: a crafting grid's, a furnace's, a blast furnace's, a
// smoker's), and whether it is open and shows only what can be made.
struct RecipeBookChangeSettings {
    static constexpr u32 kBooks = 4;
    u32 book;
    bool open, filtering;
    static RecipeBookChangeSettings decode(Reader& r) {
        RecipeBookChangeSettings p;
        p.book = r.varint();
        if (p.book >= kBooks) r.ok = false;  // readEnum
        p.open = r.boolean();
        p.filtering = r.boolean();
        return p;
    }
};

// ServerboundRecipeBookSeenRecipePacket: its client has looked at a display that was highlighted - any VarInt.
struct RecipeBookSeenRecipe {
    u32 recipe;
    static RecipeBookSeenRecipe decode(Reader& r) { return {r.varint()}; }
};

// ServerboundContainerSlotStateChangedPacket: a slot of a crafter is shut, or opened.
struct ContainerSlotStateChanged {
    u32 slot;
    u32 container_id;
    bool enabled;  // newState
    static ContainerSlotStateChanged decode(Reader& r) {
        ContainerSlotStateChanged p;
        p.slot = r.varint();
        p.container_id = r.varint();
        p.enabled = r.u8v() != 0;
        return p;
    }
};

// 26.x: the left mouse button, whatever it hit - the air, a block, an entity (then `attack`
// comes first). Replaces `swing`: no hand, the server reads the animation off the main hand's
// item. No payload.
struct Punch {
    static Punch decode(Reader&) { return {}; }
};

// Middle click on a block ("pick block"). 26.x: the server finds the item and moves it into
// the hand; the client only says which block.
struct PickItemFromBlock {
    BlockPos pos;
    bool include_data;  // ctrl held: take the block entity's data along
    static PickItemFromBlock decode(Reader& r) {
        PickItemFromBlock p;
        p.pos = unpack_block_pos(r.be64());
        p.include_data = r.boolean();
        return p;
    }
};

// LastSeenMessages.Update: how far the client's window over the signed messages it was sent has
// moved since it last said, which of the 20 in the window it has seen (FixedBitSet(20): three
// bytes, bit i in byte i / 8), and a checksum of those - 0 for "do not check".
struct LastSeenUpdate {
    u32 offset = 0;
    u32 acknowledged = 0;  // the three bytes, little-endian: bits 20..23 are no message
    u8 checksum = 0;
    static LastSeenUpdate decode(Reader& r) {
        LastSeenUpdate u;
        u.offset = r.varint();
        const auto bits = r.bytes(3);
        if (bits.size() == 3) u.acknowledged = bits[0] | static_cast<u32>(bits[1]) << 8 | static_cast<u32>(bits[2]) << 16;
        u.checksum = r.u8v();
        return u;
    }
};

// What a player typed into the chat. ServerboundChatPacket: the message (256 chars), when it
// was typed (ms), a salt, an optional 256-byte signature over all of it, what the sender has seen.
struct Chat {
    static constexpr u32 kMaxChars = 256;
    std::string_view message;
    i64 timestamp = 0;
    i64 salt = 0;
    const u8* signature = nullptr;  // 256 bytes of the packet's; null: none
    LastSeenUpdate last_seen;
    static Chat decode(Reader& r) {
        Chat c;
        c.message = r.utf(kMaxChars);
        c.timestamp = static_cast<i64>(r.be64());
        c.salt = static_cast<i64>(r.be64());
        if (r.boolean()) c.signature = r.bytes(256).data();
        c.last_seen = LastSeenUpdate::decode(r);
        return c;
    }
};

// A command typed into the chat, without its slash. chat_command when nothing in it can be
// signed; chat_command_signed when it has message arguments (a /say's text, a kick's reason) -
// with a signature for each of them from a client that has a chat session, with none from one
// that has not.
struct ChatCommand {
    static constexpr u32 kMaxChars = 32767;   // readUtf()
    static constexpr u32 kMaxSignatures = 8;  // ArgumentSignatures
    std::string_view command;
    bool is_signed = false;  // came as chat_command_signed
    i64 timestamp = 0, salt = 0;
    u32 signatures = 0;
    std::string_view signed_names[kMaxSignatures];  // the arguments it signed,
    const u8* signature[kMaxSignatures] = {};       // and 256 bytes for each
    LastSeenUpdate last_seen;
    static ChatCommand decode(Reader& r) {
        ChatCommand c;
        c.command = r.utf(kMaxChars);
        return c;
    }
    // ServerboundChatCommandSignedPacket: command, timestamp, salt, up to 8 (argument name of 16
    // chars, 256-byte signature), then LastSeenMessages.Update.
    static ChatCommand decode_signed(Reader& r) {
        ChatCommand c;
        c.command = r.utf(kMaxChars);
        c.is_signed = true;
        c.timestamp = static_cast<i64>(r.be64());
        c.salt = static_cast<i64>(r.be64());
        c.signatures = r.varint();
        if (c.signatures > kMaxSignatures) {
            r.ok = false;
            c.signatures = 0;
        }
        for (u32 i = 0; i < c.signatures && r.ok; ++i) {
            c.signed_names[i] = r.utf(16);
            c.signature[i] = r.bytes(256).data();
        }
        c.last_seen = LastSeenUpdate::decode(r);
        return c;
    }
};

// command_suggestion: the client asks what could come next in a line it is typing - for the
// arguments whose suggestions it was told to ask the server for (minecraft:ask_server). The id
// comes back with the answer; the line is as typed, with its slash, at most 32500 chars.
struct CommandSuggestion {
    static constexpr u32 kMaxChars = 32500;
    u32 id;
    std::string_view command;
    static CommandSuggestion decode(Reader& r) {
        CommandSuggestion c;
        c.id = r.varint();
        c.command = r.utf(kMaxChars);
        return c;
    }
};

// chat_ack: the client's window has moved by this much, said between two messages of its own.
struct ChatAck {
    u32 offset;
    static ChatAck decode(Reader& r) { return {r.varint()}; }
};

// chat_session_update - RemoteChatSession.Data: a session id, and ProfilePublicKey.Data: when
// the key expires (ms), the key (X.509, at most 512 bytes), Mojang's signature of both (at most
// 4096). It is told to everybody in these very bytes (PlayerInfoChat): `encoded`.
struct ChatSessionUpdate {
    Uuid session;
    i64 expires_at;
    std::span<const u8> key, signature;
    static ChatSessionUpdate decode(Reader& r) {
        ChatSessionUpdate c;
        c.session = r.uuid();
        c.expires_at = static_cast<i64>(r.be64());
        c.key = r.byte_array(512);
        c.signature = r.byte_array(4096);
        return c;
    }
    usize encoded_bound() const { return 16 + 8 + kVarIntMaxBytes + key.size() + kVarIntMaxBytes + signature.size(); }
    u8* encoded(u8* p) const {
        p = put_be64(put_uuid(p, session), static_cast<u64>(expires_at));
        p = put_bytes(put_varint(p, static_cast<u32>(key.size())), key.data(), key.size());
        return put_bytes(put_varint(p, static_cast<u32>(signature.size())), signature.data(), signature.size());
    }
};

struct PlayerCommand {
    // ServerboundPlayerCommandPacket.Action ordinals. 26.x: sneaking is no longer here - it
    // arrives as the shift bit of player_input.
    enum : u32 {
        kStopSleeping,
        kStartSprinting,
        kStopSprinting,
        kStartRidingJump,
        kStopRidingJump,
        kOpenInventory,
        kStartFallFlying,
        kActionCount
    };
    u32 entity_id;  // the client's own id; vanilla ignores it
    u32 action;
    u32 data;  // jump strength for kStartRidingJump
    static PlayerCommand decode(Reader& r) {
        PlayerCommand c;
        c.entity_id = r.varint();
        c.action = r.varint();
        c.data = r.varint();
        if (c.action >= kActionCount) r.ok = false;  // readEnum throws
        return c;
    }
};

// The client has taken a batch of chunks (chunk_batch_start ... chunk_batch_finished) and says
// how many a tick it would like from here on (ChunkBatchSizeCalculator): PlayerChunkSender paces
// by it.
struct ChunkBatchReceived {
    float desired_chunks_per_tick;
    static ChunkBatchReceived decode(Reader& r) { return {r.f32()}; }
};

// ServerboundMoveVehiclePacket: where what it steers is now, by the client's word (PositionAndRotation, and whether that stands).
struct MoveVehicle {
    double x, y, z;
    float yaw, pitch;
    bool on_ground;
    static MoveVehicle decode(Reader& r) {
        MoveVehicle m;
        m.x = r.f64(), m.y = r.f64(), m.z = r.f64();
        m.yaw = r.f32(), m.pitch = r.f32();
        m.on_ground = r.boolean();
        return m;
    }
};

// ServerboundPaddleBoatPacket: which of its two paddles move.
struct PaddleBoat {
    bool left, right;
    static PaddleBoat decode(Reader& r) {
        PaddleBoat b;
        b.left = r.boolean(), b.right = r.boolean();
        return b;
    }
};

struct PlayerInput {  // which movement keys are held
    static constexpr u8 kForward = 1, kBackward = 2, kLeft = 4, kRight = 8, kJump = 16, kShift = 32, kSprint = 64;
    u8 flags;
    static PlayerInput decode(Reader& r) { return {r.u8v()}; }
};

struct PlayerAbilities {
    static constexpr u8 kFlying = 2;
    u8 flags;
    static PlayerAbilities decode(Reader& r) { return {r.u8v()}; }
};

// spectator_action: a spectator's click on an entity, to look through its eyes. An OptionalInt
// (OPTIONAL_VAR_INT: the id + 1, 0 for none).
struct SpectatorAction {
    bool has_entity;
    i32 entity_id;
    static SpectatorAction decode(Reader& r) {
        const u32 v = r.varint();
        return {v != 0, static_cast<i32>(v - 1)};
    }
};

// client_command (ServerboundClientCommandPacket): one enum - PERFORM_RESPAWN (the death
// screen's button), REQUEST_STATS, REQUEST_GAMERULE_VALUES.
struct ClientCommand {
    static constexpr u32 kPerformRespawn = 0, kRequestStats = 1, kRequestGameRules = 2, kActionCount = 3;
    u32 action;
    static ClientCommand decode(Reader& r) {
        const ClientCommand c{r.varint()};
        if (c.action >= kActionCount) r.ok = false;  // readEnum throws
        return c;
    }
};

// teleport_to_entity: a spectator's pick in its menu of players - by UUID.
struct TeleportToEntity {
    Uuid uuid;
    static TeleportToEntity decode(Reader& r) { return {r.uuid()}; }
};

// change_game_mode: the game mode switcher (F3 + F4). GameType.STREAM_CODEC: a VarInt, and an
// id there is no mode of is survival.
struct ChangeGameMode {
    u32 mode;
    static ChangeGameMode decode(Reader& r) { return {r.varint()}; }
};

// move_player_pos / _pos_rot / _rot / _status_only share one shape; flags: bit0 on ground,
// bit1 horizontal collision.
struct MovePlayer {
    double x, y, z;
    float yaw, pitch;
    u8 flags;
    static MovePlayer decode_pos(Reader& r) {
        MovePlayer m{};
        m.x = r.f64();
        m.y = r.f64();
        m.z = r.f64();
        m.flags = r.u8v();
        return m;
    }
    static MovePlayer decode_pos_rot(Reader& r) {
        MovePlayer m{};
        m.x = r.f64();
        m.y = r.f64();
        m.z = r.f64();
        m.yaw = r.f32();
        m.pitch = r.f32();
        m.flags = r.u8v();
        return m;
    }
    static MovePlayer decode_rot(Reader& r) {
        MovePlayer m{};
        m.yaw = r.f32();
        m.pitch = r.f32();
        m.flags = r.u8v();
        return m;
    }
    static MovePlayer decode_status(Reader& r) {
        MovePlayer m{};
        m.flags = r.u8v();
        return m;
    }
    static constexpr u8 kOnGround = 1, kHorizontalCollision = 2;
};

// What the screens of the blocks of a game master (GameMasterBlock) send. readIdentifier is readUtf(32767) that
// Identifier.parse must take, or the packet does not decode; readEnum is a VarInt that must be an ordinal.
namespace detail {
inline std::string_view identifier(Reader& r) {
    const std::string_view s = r.utf(32767);
    Identifier id;
    if (!parse_identifier(s, id)) r.ok = false;
    return s;
}
inline u32 ordinal(Reader& r, u32 count) {
    const u32 v = r.varint();
    if (v >= count) r.ok = false;
    return v;
}
}  // namespace detail

// set_game_rule (ServerboundSetGameRulePacket): what an operator has set on the screen of the game rules. A list of 256 at the
// most: a rule by its number in the registry `game_rule`, and what it is to be, as a text. (26.4 had its name there, texts of any
// length, and no bound to the list.) A number the registry - of `rules` entries - has none for does not decode.
struct SetGameRule {
    static constexpr u32 kMostEntries = 256, kMostValue = 64;
    struct Entry {
        u32 rule;
        std::string_view value;
    };
    u32 count = 0;
    Reader entries;  // ...which begin here: next() reads one after the other
    static SetGameRule decode(Reader& r, u32 rules) {
        const u32 count = r.varint();
        if (count > kMostEntries) r.ok = false;
        const SetGameRule p{count, r};
        for (u32 i = 0; i < count && r.ok; ++i)
            if (next(r).rule >= rules) r.ok = false;
        return p;
    }
    static Entry next(Reader& r) {
        const u32 rule = r.varint();
        return {rule, r.utf(kMostValue)};
    }
};

// ServerboundSetJigsawBlockPacket: the block, its name, target, pool, final state, joint (a name: "JointType.CODEC.byName(
// readUtf(), ALIGNED)" - rollable, or aligned for anything else), selection priority, placement priority - in that order
// on the wire (the class has them the other way).
struct SetJigsawBlock {
    BlockPos pos;
    std::string_view name, target, pool, final_state;
    u32 joint = 0;
    i32 selection_priority = 0, placement_priority = 0;
    static SetJigsawBlock decode(Reader& r) {
        SetJigsawBlock p;
        p.pos = unpack_block_pos(r.be64());
        p.name = detail::identifier(r);
        p.target = detail::identifier(r);
        p.pool = detail::identifier(r);
        p.final_state = r.utf(32767);
        p.joint = r.utf(32767) == "rollable" ? 0 : 1;
        p.selection_priority = static_cast<i32>(r.varint());
        p.placement_priority = static_cast<i32>(r.varint());
        return p;
    }
};

// ServerboundJigsawGeneratePacket: the block, how many levels - any VarInt; the screen's slider goes from 0 to 20 -, and whether
// the jigsaw blocks of what is made stay jigsaw blocks.
struct JigsawGenerate {
    BlockPos pos;
    i32 levels = 0;
    bool keep_jigsaws = false;
    static JigsawGenerate decode(Reader& r) {
        JigsawGenerate p;
        p.pos = unpack_block_pos(r.be64());
        p.levels = static_cast<i32>(r.varint());
        p.keep_jigsaws = r.boolean();
        return p;
    }
};

// ServerboundSetStructureBlockPacket: the block, what to do (UpdateType: update data, save, load, scan), the mode,
// the name, the offset (three bytes, each held to -48..48) and the size (three, 0..48), the mirror (readEnum), the
// rotation (Rotation.STREAM_CODEC: an id that wraps), the metadata (128 characters), the integrity (held to 0..1),
// the seed (a VarLong) and a byte of flags: 1 ignore entities, 2 show air, 4 show the bounding box, 8 strict.
struct SetStructureBlock {
    BlockPos pos;
    u32 update_type = 0, mode = 0, mirror = 0, rotation = 0;
    std::string_view name, data;
    i32 offset[3] = {0, 0, 0}, size[3] = {0, 0, 0};
    float integrity = 1.0f;
    i64 seed = 0;
    bool ignore_entities = false, strict = false, show_air = false, show_bounding_box = false;
    static SetStructureBlock decode(Reader& r) {
        SetStructureBlock p;
        p.pos = unpack_block_pos(r.be64());
        p.update_type = detail::ordinal(r, 4);
        p.mode = detail::ordinal(r, 4);
        p.name = r.utf(32767);
        for (i32& v : p.offset) v = std::clamp<i32>(static_cast<i8>(r.u8v()), -48, 48);
        for (i32& v : p.size) v = std::clamp<i32>(static_cast<i8>(r.u8v()), 0, 48);
        p.mirror = detail::ordinal(r, 3);
        p.rotation = r.varint() & 3;  // (ByIdMap.continuous ... WRAP over four: Math.floorMod)
        p.data = r.utf(128);
        const float integrity = r.f32();
        // Math.clamp(integrity, 0, 1), which leaves a NaN what it is: here it is nought.
        p.integrity = !(integrity > 0.0f) ? 0.0f : std::min(integrity, 1.0f);
        u64 seed = 0;
        for (u32 shift = 0;; shift += 7) {  // readVarLong
            if (shift >= 70) {
                r.ok = false;
                break;
            }
            const u8 b = r.u8v();
            seed |= static_cast<u64>(b & 0x7F) << shift;
            if (!(b & 0x80) || !r.ok) break;
        }
        p.seed = static_cast<i64>(seed);
        const u8 flags = r.u8v();
        p.ignore_entities = flags & 1, p.show_air = flags & 2, p.show_bounding_box = flags & 4, p.strict = flags & 8;
        return p;
    }
};

// ServerboundSetCommandBlockPacket: the block, its command (readUtf: 32767), its mode (readEnum: an index of
// CommandBlockEntity.Mode - SEQUENCE, AUTO, REDSTONE - and one beyond them throws), then a byte of flags: 1 it tracks its
// output, 2 it is conditional, 4 it is automatic.
struct SetCommandBlock {
    BlockPos pos;
    std::string_view command;
    u32 mode = 2;
    bool track_output = false, conditional = false, automatic = false;
    static SetCommandBlock decode(Reader& r) {
        SetCommandBlock p;
        p.pos = unpack_block_pos(r.be64());
        p.command = r.utf(32767);
        p.mode = r.varint();
        if (p.mode > 2) r.ok = false;
        const u8 flags = r.u8v();
        p.track_output = flags & 1, p.conditional = flags & 2, p.automatic = flags & 4;
        return p;
    }
};

// ServerboundSetCommandMinecartPacket: the minecart's entity id, its command, whether it tracks its output.
struct SetCommandMinecart {
    u32 entity = 0;
    std::string_view command;
    bool track_output = false;
    static SetCommandMinecart decode(Reader& r) {
        SetCommandMinecart p;
        p.entity = r.varint();
        p.command = r.utf(32767);
        p.track_output = r.boolean();
        return p;
    }
};

// ServerboundSetTestBlockPacket: the block, its mode (TestBlockMode.STREAM_CODEC: an id, the first mode for one
// that is none) and its message (STRING_UTF8).
struct SetTestBlock {
    BlockPos pos;
    u32 mode = 0;
    std::string_view message;
    static SetTestBlock decode(Reader& r) {
        SetTestBlock p;
        p.pos = unpack_block_pos(r.be64());
        p.mode = r.varint();
        if (p.mode >= 4) p.mode = 0;  // (ByIdMap ... ZERO)
        p.message = r.utf(32767);
        return p;
    }
};

// ServerboundTestInstanceBlockActionPacket: the block, what to do (an id - init, query, set, reset, save, export, run -
// the first for one that is none), and what its screen holds (TestInstanceBlockEntity.Data.STREAM_CODEC: the test,
// optional; the size, three VarInts; the rotation, an id that wraps; ignore entities; the status, an id - the first
// for one that is none; the error message, an optional component - a network NBT tag, left as it came).
struct TestInstanceBlockAction {
    BlockPos pos;
    u32 action = 0;
    bool has_test = false;
    std::string_view test;
    i32 size[3] = {0, 0, 0};
    u32 rotation = 0, status = 0;
    bool ignore_entities = false;
    std::span<const u8> error;  // empty: none
    static TestInstanceBlockAction decode(Reader& r) {
        TestInstanceBlockAction p;
        p.pos = unpack_block_pos(r.be64());
        p.action = r.varint();
        if (p.action >= 7) p.action = 0;
        p.has_test = r.boolean();
        if (p.has_test) p.test = detail::identifier(r);
        for (i32& v : p.size) v = static_cast<i32>(r.varint());
        p.rotation = r.varint() & 3;
        p.ignore_entities = r.boolean();
        p.status = r.varint();
        if (p.status >= 3) p.status = 0;
        if (r.boolean()) {  // (how long the tag is, its reader says: server/blocks/game_master.cpp takes it, all that is left)
            p.error = {r.p, r.remaining()};
            if (p.error.empty()) r.ok = false;
            r.p = r.end;
        }
        return p;
    }
};

// ServerboundSetBeaconPacket: the two effects of a beacon's screen, each optional (a bool, then MobEffect.STREAM_CODEC:
// a holder of the registry - its id, which must be one).
struct SetBeacon {
    bool has_primary = false, has_secondary = false;
    u32 primary = 0, secondary = 0;
    static SetBeacon decode(Reader& r) {
        SetBeacon p;
        p.has_primary = r.boolean();
        if (p.has_primary) p.primary = r.varint();
        p.has_secondary = r.boolean();
        if (p.has_secondary) p.secondary = r.varint();
        return p;
    }
};

// ServerboundSelectTradePacket: which of the offers its client has picked - any VarInt.
struct SelectTrade {
    i32 item = 0;
    static SelectTrade decode(Reader& r) { return {static_cast<i32>(r.varint())}; }
};

// ServerboundSeenAdvancementsPacket: what the advancements screen is at (readEnum) - OPENED_TAB, and the root whose tree it shows
// (readIdentifier), or CLOSED_SCREEN, and nothing.
struct SeenAdvancements {
    static constexpr u32 kOpenedTab = 0, kActionCount = 2;
    u32 action = 0;
    Identifier tab;  // (views into the packet)
    static SeenAdvancements decode(Reader& r) {
        SeenAdvancements s;
        s.action = detail::ordinal(r, kActionCount);
        if (s.action == kOpenedTab && !parse_identifier(r.utf(32767), s.tab)) r.ok = false;
        return s;
    }
};

// ServerboundCustomClickActionPacket (in play and in the configuration): what a click event or a dialog's button of the type
// `custom` has to tell the server - an identifier, and within so many bytes a tag, or the one byte of none
// ("optionalTagCodec(...).apply(lengthPrefixed(65536))": what lies behind the tag is passed over). Whether that is a tag:
// server/custom_click.hpp.
struct CustomClickAction {
    static constexpr u32 kMostBytes = 65536;
    Identifier id;  // (views into the packet)
    std::span<const u8> payload;
    static CustomClickAction decode(Reader& r) {
        CustomClickAction c;
        if (!parse_identifier(r.utf(32767), c.id)) r.ok = false;
        c.payload = r.byte_array(kMostBytes);
        return c;
    }
};

}  // namespace sb
}  // namespace proto
