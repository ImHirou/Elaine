// SPDX-License-Identifier: GPL-3.0-or-later
// `damage_type/*.json` (DamageType.DIRECT_CODEC): what a kind of damage is called in the message of a death, whether the
// difficulty makes more of it, how hungry a hit of it makes, how whoever is hurt by it sounds - as rows by its number
// (gen::damage::kTypes).
//
// What a tag says of one - that it goes through armor, that it is fire - is no part of its file: of the jar's the rows have the
// jar's tags, and what a pack's tags say of these and of its own is put over the rows by whoever reads the tags.
#include <string>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server::packs {

void read_damage_types(const Reading& r, Once& out) {
    namespace damage = proto::gen::damage;
    constexpr std::string_view kFolder = "damage_type";
    // In the message of whoever dies of it, and so in a packet to everybody. (Of the jar's the longest has seventeen letters.)
    constexpr usize kMostName = 1024;
    if (!r.wants(kFolder)) return;
    const Numbers::Of& all = r.numbers.of(kFolder);
    // (One whose file is wrong: as `generic`, and in no tag. What hurts by it hurts.)
    damage::Type none = damage::jar::kTypes[damage::kGeneric];
    none.tags = 0, none.exhaustion = 0.0f;
    std::vector<damage::Type> rows = r.rows<damage::Type>(kFolder, damage::jar::kTypes, none);
    std::vector<std::string> words(rows.size() * 2);  // of each its name and its message's
    std::vector<bool> said(rows.size());              // ...which is another than its row has
    for (u32 n = damage::kCount; n < rows.size(); ++n) words[n * 2] = proto::reg::damage_type::names()[n];
    r.each(kFolder, [&](const Element& e, std::string& why) {
        static constexpr std::string_view kScalings[] = {"never", "when_caused_by_living_non_player", "always"};
        static constexpr std::string_view kEffects[] = {"hurt", "thorns", "drowning", "burning", "poking", "freezing"};
        static constexpr std::string_view kMessages[] = {"default", "fall_variants", "intentional_game_design"};
        Record its(r, e, why);
        std::string message = its.text("message_id");
        const u32 scaling = its.one_of("scaling", kScalings);
        const float exhaustion = its.number("exhaustion");
        const u32 effects = its.one_of_or("effects", kEffects, damage::kEffectHurt);
        const u32 death = its.one_of_or("death_message_type", kMessages, damage::kMessageDefault);
        if (its.good() && message.size() > kMostName) its.no("The name of its message is too long: " + message.substr(0, 64));
        if (!its.good() || !r.files.may().keep(sizeof(damage::Type) + message.size())) return false;
        const u32 number = all.find(e.id);
        damage::Type& row = rows[number];
        row.exhaustion = exhaustion;
        row.effects = static_cast<u8>(effects), row.scaling = static_cast<u8>(scaling);
        row.death_message = static_cast<u8>(death);
        words[number * 2 + 1] = std::move(message), said[number] = true;
        return true;
    });
    const std::span<const std::string> kept = out.rows.hold(std::move(words));
    for (u32 n = 0; n < rows.size(); ++n) {
        if (!kept[n * 2].empty()) rows[n].name = kept[n * 2];
        if (said[n]) rows[n].message_id = kept[n * 2 + 1];
    }
    out.rows.take(damage::kTypes, std::move(rows));
}

}  // namespace server::packs
