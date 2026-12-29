// SPDX-License-Identifier: GPL-3.0-or-later
// custom_payload: what a client says of itself, in the configuration as in play - what it is ("minecraft:brand"), and since 26.4
// which mods it has, with what each of those has to say ("minecraft:mod_list"; the client that Mojang ships names none). Nothing
// is done with either: vanilla shows them where a player is named in a crash report (ServerPlayer.debugInfo). But each is to be
// said once, and who says it twice is put out. What comes by any other channel is thrown away.
#pragma once

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "proto/identifier.hpp"
#include "proto/wire.hpp"

namespace server {

// ServerboundCustomPayloadPacket.STREAM_CODEC, ServerCommonPacketListenerImpl.handleCustomPayload and ClientDebugInfo, which
// goes with its connection from the configuration to play (CommonListenerCookie) and from a dimension to the next.
struct ClientSays {
    static constexpr u32 kMostUnknown = 32767;      // DiscardedPayload.codec: bytes, of a channel that is not one of the two
    static constexpr u32 kMostMods = 8192;          // ModListPayload.MAX_MOD_ENTRY_COUNT
    static constexpr u32 kMostModName = 256;        // MAX_MOD_ID_SIZE
    static constexpr u32 kMostOfAMod = 32;          // PropertyMap.MAX_PROPERTY_COUNT
    static constexpr u32 kMostPropertyName = 64;    // MAX_PROPERTY_ID_SIZE
    static constexpr u32 kMostValue = 128;          // MAX_PROPERTY_VALUE_SIZE
    static constexpr u32 kMostProperties = 262144;  // ClientDebugInfo.MAX_ALLOWED_PROPERTIES: of all of them
    static constexpr u32 kQuota = 8388608;          // ClientDebugInfo.quota: of the characters of all of them
    // Of so many it is remembered that they were said. (Vanilla keeps them all. Who has more can say one of the others twice.)
    static constexpr usize kMostKept = 1024;

    bool branded = false;
    u32 properties = 0;      // how many it has named
    u32 quota = kQuota;      // how many characters more they may have
    std::vector<u64> named;  // ...and which: a mod and one of its properties each, as a hash, in order

    // kUnreadable: vanilla's decoder throws. kFails: its handler does (IllegalStateException), and the client is told that its
    // packet could not be handled ("disconnect.packetError").
    enum class Took : u8 { kFine, kUnreadable, kFails };
    Took take(proto::Reader& r) {
        proto::Identifier channel;
        if (!proto::parse_identifier(r.utf(32767), channel) || !r.ok) return Took::kUnreadable;
        if (channel.ns == "minecraft" && channel.path == "brand") {
            r.utf(32767);
            if (!r.done()) return Took::kUnreadable;
            return std::exchange(branded, true) ? Took::kFails : Took::kFine;  // "Brand already set to ..."
        }
        if (channel.ns == "minecraft" && channel.path == "mod_list") return take_mods(r);
        return r.remaining() <= kMostUnknown ? Took::kFine : Took::kUnreadable;
    }

  private:
    Took take_mods(proto::Reader& r) {
        const auto whole = [](const proto::Identifier& id) { return std::string(id.ns).append(":").append(id.path); };
        // ClientDebugInfo.estimatedCost: "getNamespace()" and "getPath()", without what stands between them.
        const auto cost = [](const proto::Identifier& id) { return static_cast<u32>(id.ns.size() + id.path.size()); };
        // Each property and what it costs, by its mod; of a mod that is named twice in one list, and of a property that a mod has
        // twice, the last is what was said (a HashMap).
        std::map<std::string, std::map<u64, u32>> said;
        const u32 mods = r.varint();
        if (mods > kMostMods) return Took::kUnreadable;
        for (u32 i = 0; i < mods; ++i) {
            proto::Identifier mod;
            if (!proto::parse_identifier(r.utf(kMostModName), mod) || !r.ok) return Took::kUnreadable;
            const std::string name = whole(mod);
            std::map<u64, u32>& its = said[name];
            its.clear();
            const u32 count = r.varint();
            if (count > kMostOfAMod) return Took::kUnreadable;
            for (u32 k = 0; k < count; ++k) {
                proto::Identifier property;
                if (!proto::parse_identifier(r.utf(kMostPropertyName), property) || !r.ok) return Took::kUnreadable;
                const std::string_view value = r.utf(kMostValue);
                its[std::hash<std::string>{}(name + "/" + whole(property))] =
                    cost(mod) + cost(property) + static_cast<u32>(proto::utf16_units(value));
            }
        }
        if (!r.done()) return Took::kUnreadable;
        for (const auto& [name, its] : said) {
            for (const auto& [one, characters] : its) {
                if (properties >= kMostProperties) return Took::kFails;  // "Max number of mod properties reached"
                if (characters > quota) return Took::kFails;             // "Max property storage quota reached"
                quota -= characters;
                const auto at = std::lower_bound(named.begin(), named.end(), one);
                if (at != named.end() && *at == one) return Took::kFails;  // "Duplicate mod property: ..."
                ++properties;
                if (named.size() < kMostKept) named.insert(at, one);
            }
        }
        return Took::kFine;
    }
};

}  // namespace server
