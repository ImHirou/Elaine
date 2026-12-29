// SPDX-License-Identifier: GPL-3.0-or-later
// How large the body of a play packet from a client can be, by its id, and whether anybody here reads it.
//
// Vanilla learns the first of the two as it decodes: every string, list and array of a codec has its own bound, and a
// body with bytes left over is an error. A reactor does not decode. It holds a body against this table before it copies
// it for its owner (Reactor::pass_on), so that nobody is handed two megabytes that call themselves a change of slot.
//
// A number here is therefore the most the packet's STREAM_CODEC can read (`mcgen.py codec <packet>`), whoever wrote it:
// a VarInt is five bytes, a char of a string three. Never what a client is likely to send: too large a number costs a copy,
// too small a one puts players out. Whether the packet is well-formed is for its reader to say (Game::on_packet).
#pragma once

#include <array>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include "proto/frame.hpp"
#include "proto/gen/current.hpp"

namespace proto {

namespace detail {

inline constexpr u32 kVar = kVarIntMaxBytes;  // a VarInt; an enum, an id of a registry, a container's id are one
inline constexpr u32 utf(u32 chars) { return kVar + 3 * chars; }  // Utf8String.read
inline constexpr u32 kUtf = utf(32767);                           // readUtf(), an Identifier
inline constexpr u32 kBool = 1, kPos = 8, kLong = 8, kFloat = 4, kDouble = 8, kUuid = 16;
inline constexpr u32 kSignature = 256;          // MessageSignature
inline constexpr u32 kLastSeen = kVar + 3 + 1;  // LastSeenMessages.Update: an offset, a set of 20 bits, a checksum
// NBT, components, a list without a bound: whatever a frame holds, which is kMaxBody. Of what is read here the reader is
// handed no more than kMaxInflated and a byte: more than that it refuses unread (Game::on_packet, a creative slot).
inline constexpr u32 kAnyFrame = kMaxBody, kAnyRead = kMaxInflated;
// HashedStack: a flag, the item, its count, up to 256 components with a hash each, up to 256 removed ones.
inline constexpr u32 kHashedStack = kBool + 2 * kVar + (kVar + 256 * (kVar + 4)) + (kVar + 256 * kVar);

constexpr std::array<BodyLimit, ids::play::sb::kCount> play_body_limits() {
    namespace id = ids::play::sb;
    std::array<BodyLimit, id::kCount> limits{};
    std::array<bool, id::kCount> entered{};
    const auto enter = [&](u32 which, u32 bytes, bool read) {
        if (entered[which]) std::abort();  // twice (which is no constant expression, and does not compile)
        entered[which] = true;
        limits[which] = {bytes, read};
    };

    // ---- what Game::on_packet has a case for
    const auto read = [&](u32 which, u32 bytes) { enter(which, bytes, true); };
    read(id::kAcceptTeleportation, kVar + 3 * kDouble + 2 * kFloat);
    read(id::kAttack, kVar);
    read(id::kBundleItemSelected, 2 * kVar);
    read(id::kChangeGameMode, kVar);
    read(id::kChatAck, kVar);
    read(id::kChatCommand, kUtf);
    read(id::kChatCommandSigned, kUtf + 2 * kLong + kVar + 8 * (utf(16) + kSignature) + kLastSeen);
    read(id::kChat, utf(256) + 2 * kLong + kBool + kSignature + kLastSeen);
    read(id::kChatSessionUpdate, kUuid + kLong + (kVar + 512) + (kVar + 4096));
    read(id::kChunkBatchReceived, kFloat);
    read(id::kClientCommand, kVar);
    read(id::kClientTickEnd, 0);
    read(id::kClientInformation, utf(16) + 1 + kVar + kBool + 1 + kVar + 2 * kBool + kVar);
    read(id::kCommandSuggestion, kVar + utf(32500));
    read(id::kConfigurationAcknowledged, 0);
    read(id::kContainerButtonClick, 2 * kVar);
    read(id::kContainerClick, 2 * kVar + 2 + 1 + kVar + (kVar + 128 * (2 + kHashedStack)) + kHashedStack);
    read(id::kContainerClose, kVar);
    read(id::kContainerSlotStateChanged, 2 * kVar + kBool);
    read(id::kCookieResponse, kUtf + kBool + kVar + 5120);
    read(id::kCustomClickAction, kUtf + kVar + 65536);
    read(id::kCustomPayload, kAnyRead);  // (a list of 8192 mods with 32 properties each: ClientSays)
    read(id::kDebugSubscriptionRequest, kVar + 32 * kVar);
    read(id::kEditBook, kVar + (kVar + 100 * utf(1024)) + kBool + utf(32));
    read(id::kInteract, 2 * kVar + (6 + kVar) + kBool);  // (Vec3.LP_STREAM_CODEC: six bytes, and a scale)
    read(id::kJigsawGenerate, kPos + kVar + kBool);
    read(id::kKeepAlive, kLong);
    read(id::kMovePlayerPos, 3 * kDouble + 1);
    read(id::kMovePlayerPosRot, 3 * kDouble + 2 * kFloat + 1);
    read(id::kMovePlayerRot, 2 * kFloat + 1);
    read(id::kMovePlayerStatusOnly, 1);
    read(id::kMoveVehicle, 3 * kDouble + 2 * kFloat + kBool);
    read(id::kPaddleBoat, 2 * kBool);
    read(id::kPickItemFromBlock, kPos + kBool);
    read(id::kPickItemFromEntity, kVar + kBool);
    read(id::kPingRequest, kLong);
    read(id::kPlaceRecipe, 2 * kVar + kBool);
    read(id::kPlayerAbilities, 1);
    read(id::kPlayerAction, kVar + kPos + 1 + kVar);
    read(id::kPlayerCommand, 3 * kVar);
    read(id::kPlayerInput, 1);
    read(id::kPlayerLoaded, 0);
    read(id::kPunch, 0);
    read(id::kRecipeBookChangeSettings, kVar + 2 * kBool);
    read(id::kRecipeBookSeenRecipe, kVar);
    read(id::kRenameItem, kUtf);
    read(id::kSeenAdvancements, kVar + kUtf);
    read(id::kSelectTrade, kVar);
    read(id::kSetBeacon, 2 * (kBool + kVar));
    read(id::kSetCarriedItem, 2);
    read(id::kSetCommandBlock, kPos + kUtf + kVar + 1);
    read(id::kSetCommandMinecart, kVar + kUtf + kBool);
    read(id::kSetCreativeModeSlot, kAnyRead);
    read(id::kSetGameRule, kVar + 256 * (kVar + utf(64)));
    read(id::kSetJigsawBlock, kPos + 5 * kUtf + 2 * kVar);
    read(id::kSetStructureBlock, kPos + 2 * kVar + kUtf + 6 + 2 * kVar + utf(128) + kFloat + 10 + 1);
    read(id::kSetTestBlock, kPos + kVar + kUtf);
    read(id::kSignUpdate, kPos + 4 * utf(384) + kVar);
    read(id::kSpectatorAction, kVar);
    read(id::kTeleportToEntity, kUuid);
    read(id::kTestInstanceBlockAction, kAnyRead);
    read(id::kUseItemOn, kVar + (kPos + kVar + 3 * kFloat + 2 * kBool) + kVar);
    read(id::kUseItem, 2 * kVar + 2 * kFloat);

    // ---- what nobody reads: it is not copied. Whoever gives one of these a case there moves it up here.
    const auto unread = [&](u32 which, u32 bytes) { enter(which, bytes, false); };
    unread(id::kBlockEntityTagQuery, kVar + kPos);
    unread(id::kChangeDifficulty, kVar);
    unread(id::kEntityTagQuery, 2 * kVar);
    unread(id::kLockDifficulty, kBool);
    unread(id::kPong, 4);
    unread(id::kResourcePack, kUuid + kVar);

    for (const bool there : entered)
        if (!there) std::abort();  // an id this version has and the table has not
    return limits;
}

}  // namespace detail

inline constexpr std::array<BodyLimit, ids::play::sb::kCount> kPlayBodyLimits = detail::play_body_limits();

// What a client is told whose packet cannot be read, as the one argument of "disconnect.genericReason": the exception of
// IdDispatchCodec.decode as Connection.exceptionCaught puts it. `names` are the state's (ids::play::sb::kNames). Of a packet
// with bytes left over PacketDecoder says so, and how many; here it says what it says of the others.
inline std::string undecodable(std::span<const std::string_view> names, u32 id) {
    std::string words = "Internal Exception: io.netty.handler.codec.DecoderException: ";
    if (id >= names.size()) return words + "Received unknown packet id " + std::to_string(static_cast<i32>(id));
    return words.append("Failed to decode packet 'serverbound/minecraft:").append(names[id]).append("'");
}

}  // namespace proto
