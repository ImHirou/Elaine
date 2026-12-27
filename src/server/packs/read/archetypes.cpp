// SPDX-License-Identifier: GPL-3.0-or-later
// What a block makes of the sulfur cube that has swallowed it: `sulfur_cube_archetype/*.json` (SulfurCubeArchetype.DIRECT_CODEC),
// as rows by their number behind that of none (gen::mobs::sulfur_cube).
//
// An archetype says of which items it is, and an item may be of several: a cube takes what all of them say
// (SulfurCube.collectEquipmentChanges). So an item of more than one has a row of its own, behind those of the registry, that is
// all of its archetypes at once, in their order.
#include <algorithm>
#include <map>
#include <span>
#include <vector>

#include "entity/attributes.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_MOBS_HPP

namespace server::packs {

namespace {

namespace cube = proto::gen::mobs::sulfur_cube;

// What touches a cube is hurt by each of its archetypes: an item is of no more of them than this. (Of the jar's it is of one.)
// And what all of them together give it is no more than any entity may have (entity::Attributes::kMostWeight).
constexpr usize kMostOfOne = 64;
constexpr usize kMostRows = 0xFFFF;

struct Gift {
    std::string id;
    double amount;
    u8 operation, attribute;
};
// One archetype: its row, but for where in the lists its gifts and its touch lie.
struct Made {
    cube::Archetype row{};
    std::vector<Gift> gifts;
    std::vector<cube::Touch> touches;
    u32 weight = 0;  // of the gifts, as entity::Attributes counts them
};

// FloatProviders.codec(0.0f): a number, or one of four by its `type`; the least of it is no less than nought.
void amount(Record& of, cube::Touch& out) {
    const Record::Both said = of.look("amount");
    if (!said.json || !Record::is_record(said.json)) {
        out.kind = cube::kAlways, out.amount[0] = of.number("amount");
    } else {
        // (CONSTANT_OR_DISPATCH_CODEC: a constant is written as its number alone.)
        if (const nbt::Tag type = said.tag.get("type"), value = said.tag.get("value");
            type.type == nbt::kString && value.numeric() && (type.str() == "constant" || type.str() == "minecraft:constant")) {
            base::ByteBuf number;
            nbt::Writer w(number);
            w.root(nbt::kFloat), w.put_float(static_cast<float>(value.as_double()));
            of.say("amount", {number.data, number.len});
        }
        of.within("amount", [&](Record& its) {
            constexpr std::string_view kTypes[] = {"minecraft:constant", "minecraft:uniform", "minecraft:clamped_normal",
                                                   "minecraft:trapezoid"};
            static_assert(cube::kAlways == 0 && cube::kUniform == 1 && cube::kClampedNormal == 2 && cube::kTrapezoid == 3);
            const std::string type = its.id("type");
            const auto at = std::ranges::find(kTypes, type);
            if (!its.good()) return;
            if (at == std::end(kTypes)) return void(its.no("Unknown registry key in minecraft:float_provider_type: " + type));
            out.kind = static_cast<cube::Amount>(at - std::begin(kTypes));
            float (&v)[4] = out.amount;
            switch (out.kind) {
                case cube::kAlways: v[0] = its.number("value"); break;
                case cube::kUniform:
                    v[0] = its.number("min_inclusive"), v[1] = its.number("max_exclusive");
                    if (its.good() && !(v[1] > v[0])) its.no("Max must be larger than min");
                    break;
                case cube::kClampedNormal:
                    v[0] = its.number("mean"), v[1] = its.number("deviation"), v[2] = its.number("min"), v[3] = its.number("max");
                    if (its.good() && !(v[3] >= v[2])) its.no("Max must be larger than min");
                    break;
                case cube::kTrapezoid:
                    v[0] = its.number("min"), v[1] = its.number("max"), v[2] = its.number("plateau");
                    if (its.good() && !(v[1] >= v[0])) its.no("Max must be larger than min");
                    if (its.good() && !(v[2] <= v[1] - v[0])) its.no("Plateau can at most be the full span");
                    break;
            }
        });
    }
    if (of.good() && out.amount[out.kind == cube::kClampedNormal ? 2 : 0] < 0.0f) of.no("Value provider too low (amount)");
}

Made archetype(Record& of, WrittenSounds& sounds) {
    constexpr std::string_view kOperations[] = {"add_value", "add_multiplied_base", "add_multiplied_total"};
    Made out;
    of.each("attribute_modifiers", [&](Record& its) {  // AttributeEntry: an attribute, and an AttributeModifier of it
        Gift gift;
        gift.attribute = static_cast<u8>(its.entry("attribute", "attribute"));
        gift.id = its.id("id");
        gift.amount = its.real("amount");
        gift.operation = static_cast<u8>(its.one_of("operation", kOperations));
        out.weight += entity::Attributes::weight_of(gift.id);
        if (out.weight > entity::Attributes::kMostWeight)
            its.no("It gives more attribute modifiers than an entity can have here");
        out.gifts.push_back(std::move(gift));
    });
    out.row.buoyant = of.flag_or("buoyant", false);
    of.within_if_there("explosion", [&](Record& its) {
        out.row.power = its.whole("power", 0);
        out.row.causes_fire = its.flag("causes_fire");
        out.row.fuse = its.whole("fuse", 1);
    });
    of.within_if_there("contact_damage", [&](Record& its) {
        cube::Touch touch{};
        touch.type = static_cast<u16>(its.entry("damage_type", "damage_type"));
        touch.by_the_cube = its.flag("attribute_to_source");
        amount(its, touch);
        out.touches.push_back(touch);
    });
    of.within("knockback_modifiers", [&](Record& its) {
        out.row.horizontal_power = its.number("horizontal_power"), out.row.vertical_power = its.number("vertical_power");
    });
    of.within("sound_settings", [&](Record& its) {
        out.row.hit_sound = sounds.of(its, "hit_sound"), out.row.push_sound = sounds.of(its, "push_sound");
        out.row.push_sound_impulse_threshold = its.number("push_sound_impulse_threshold");
        out.row.push_sound_cooldown = its.number("push_sound_cooldown");
    });
    return out;
}

// What a cube is with all of these in it: it floats if one does, the last that explodes says how, each hurts, and the last says
// how it is thrown and heard.
Made all_of(std::span<const Made* const> each) {
    Made out;
    for (const Made* const one : each) {
        const cube::Archetype before = out.row;
        out.row = one->row;
        out.row.buoyant |= before.buoyant;
        if (one->row.fuse == 0)
            out.row.fuse = before.fuse, out.row.power = before.power, out.row.causes_fire = before.causes_fire;
        out.gifts.insert(out.gifts.end(), one->gifts.begin(), one->gifts.end());
        out.touches.insert(out.touches.end(), one->touches.begin(), one->touches.end());
    }
    return out;
}

}  // namespace

void read_archetypes(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "sulfur_cube_archetype";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& all = r.numbers.of(kFolder);
    Allowance& may = r.files.may();
    // By number, behind the row of none. (One whose file is wrong, and one of the jar's that a filter took, is of no item: as
    // none.)
    std::vector<cube::Archetype> rows(all.count() + 1, cube::jar::kArchetypes[0]);
    std::vector<Made> made(all.count());
    std::map<u32, std::vector<u32>> of_item;  // an item, and the numbers of what it is of, in the order they are asked
    std::map<u32, u32> weights;               // ...and what they give together
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record its(r, e, why);
        Made one = archetype(its, sounds_of(out));
        std::vector<u32> items = its.entries("items", "item");
        std::ranges::sort(items);
        items.erase(std::ranges::unique(items).begin(), items.end());
        const auto full = [&](u32 item) {
            const auto at = of_item.find(item);
            return at != of_item.end() &&
                   (at->second.size() == kMostOfOne || weights[item] + one.weight > entity::Attributes::kMostWeight);
        };
        if (its.good() && std::ranges::any_of(items, full))
            its.no("An item of it is of more archetypes than there is room for, or they give more than an entity can have here");
        if (!its.good() || !may.keep(items.size() * 2 * sizeof(u32))) return false;
        const u32 number = all.find(e.id);
        for (const u32 item : items) of_item[item].push_back(number), weights[item] += one.weight;
        made[number] = std::move(one);
        return true;
    });

    // The lists that rows point into, in the order of the rows.
    std::vector<Gift> gifts;
    std::vector<cube::Touch> touches;
    const auto put = [&](const Made& one, cube::Archetype& row) {
        row = one.row;
        row.given = one.gifts.empty() ? 0 : static_cast<u32>(gifts.size());
        row.touch = one.touches.empty() ? 0 : static_cast<u32>(touches.size());
        row.given_count = static_cast<u16>(one.gifts.size()), row.touch_count = static_cast<u16>(one.touches.size());
        gifts.insert(gifts.end(), one.gifts.begin(), one.gifts.end());
        touches.insert(touches.end(), one.touches.begin(), one.touches.end());
    };
    std::vector<bool> there(made.size());
    for (const auto& [item, of] : of_item)
        for (const u32 number : of) there[number] = true;
    for (u32 number = 0; number < made.size(); ++number)
        if (there[number]) put(made[number], rows[number + 1]);
    // An item that is swallowed (a tag's to say) may be of none.
    if (const proto::Tags::Tag* const swallowed = r.tags().find("minecraft:item", "minecraft:sulfur_cube_swallowable"))
        for (const u32 item : swallowed->members) of_item[item];
    std::vector<cube::Swallowed> items;
    std::map<std::vector<u32>, u32> several;  // those that some item is of all of -> their row
    for (const auto& [item, of] : of_item) {
        u32 row = of.empty() ? 0 : of[0] + 1;
        if (of.size() > 1) {
            const auto [at, is_new] = several.try_emplace(of, static_cast<u32>(rows.size()));
            if (is_new) {
                std::vector<const Made*> each;
                usize given = 0;
                for (const u32 number : of) each.push_back(&made[number]), given += made[number].gifts.size();
                if (rows.size() > kMostRows || !may.keep(given * sizeof(Gift) * 2)) {
                    if (!may.over()) r.problems.wrong(kFolder, "Items are of more archetypes at once than there is room for");
                    return;
                }
                put(all_of(each), rows.emplace_back());
            }
            row = at->second;
        }
        items.push_back({static_cast<u16>(item), static_cast<u16>(row), false});
    }
    if (const proto::Tags::Tag* const swallowed = r.tags().find("minecraft:item", "minecraft:sulfur_cube_swallowable"))
        for (const u32 item : swallowed->members)
            std::ranges::lower_bound(items, item, {}, &cube::Swallowed::item)->swallowed = true;

    std::vector<std::string> ids;
    for (Gift& gift : gifts) ids.push_back(std::move(gift.id));
    const std::span<const std::string> kept = out.rows.hold(std::move(ids));
    std::vector<cube::Given> given;
    for (usize i = 0; i < gifts.size(); ++i)
        given.push_back({kept[i].c_str(), gifts[i].amount, gifts[i].operation, gifts[i].attribute});
    out.rows.take(cube::kGiven, std::move(given));
    out.rows.take(cube::kTouches, std::move(touches));
    out.rows.take(cube::kArchetypes, std::move(rows));
    out.rows.take(cube::kSwallowed, std::move(items));
}

}  // namespace server::packs
