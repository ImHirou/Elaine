// SPDX-License-Identifier: GPL-3.0-or-later
// Names that became others, and block states: the fixes behind 71 of a hundred templates.
#include "nbt/upgrade/steps.hpp"

namespace nbt::upgrade {

namespace {

// DataFixers.createRenamer: "map.getOrDefault(NamespacedSchema.ensureNamespaced(name), name)", of names that have one; and of
// names that have none (kAttributes) createRenamerNoNamespace: "map.getOrDefault(id, id)". "" for a name that stays.
sv new_name(const Step& step, sv name) {
    const auto of = [&](sv id) {
        for (const Rename& r : step.names)
            if (r.from == id) return r.to;
        return sv();
    };
    if (const sv to = of(name); !to.empty() || !lacks_namespace(name)) return to;
    return of(namespaced(name));
}

bool connected(sv side) { return side != "none"; }

}  // namespace

// ItemRenameFix, LegacyBlockRenameFix ("for block"), NamespacedTypeRenameFix
void rename_name(Tree& t, const Step& step, Said&) {
    if (!is_text(&t)) return;
    if (const sv to = new_name(step, t.str()); !to.empty()) t = text(to);
}

// LegacyBlockRenameFix.fixFlatBlockState: what stands before the first "[" or "{".
void rename_flat_state(Tree& t, const Step& step, Said&) {
    if (!is_text(&t)) return;
    const sv state = t.str();
    usize end = state.size();
    if (const usize at = state.find('['); at != sv::npos && at > 0) end = at;
    if (const usize at = state.find('{'); at != sv::npos && at > 0) end = std::min(end, at);
    if (const sv to = new_name(step, state.substr(0, end)); !to.empty()) t = text(std::string(to).append(state.substr(end)));
}

// LegacyBlockRenameFix.fixBlockState
void rename_state(Tree& t, const Step& step, Said& said) {
    if (Tree* const name = get(t, "Name")) rename_name(*name, step, said);
}

// SimplestEntityRenameFix, BlockEntityRenameFix: the tag's id. (EntityZombifiedPiglinRenameFix's names of entities go by
// rename_name.)
void rename_entity(Tree& t, const Step& step, Said& said) {
    if (Tree* const id = get(t, "id")) rename_name(*id, step, said);
}

void wall_property(Tree& t, const Step&, Said&) {
    Tree* const properties = get(t, "Properties");
    if (!properties) return;
    for (const sv side : {"east", "west", "north", "south"})
        fix_string(get(*properties, side), [](sv value) { return value == "true" ? sv("low") : sv("none"); });
}

void legacy_jigsaw_rotation(Tree& t, const Step&, Said&) {
    static constexpr Rename kRenames[] = {{"down", "down_south"}, {"up", "up_north"},  {"north", "north_up"},
                                          {"south", "south_up"},  {"west", "west_up"}, {"east", "east_up"}};
    Tree* const properties = get(t, "Properties");
    if (!properties) return;
    const Tree facing = take(*properties, "facing");
    sv to = text_or(&facing, "north");
    for (const Rename& r : kRenames)
        if (r.from == to) {
            to = r.to;
            break;
        }
    set(*properties, "orientation", text(to));
}

void redstone_wire_connections(Tree& t, const Step&, Said&) {
    Tree* const properties = get(t, "Properties");
    if (!properties) return;
    Tree* const sides[4] = {get(*properties, "east"), get(*properties, "west"), get(*properties, "north"),
                            get(*properties, "south")};
    bool is[4];
    for (int i = 0; i < 4; ++i) is[i] = connected(text_or(sides[i], "none"));
    const bool eastwest = is[0] || is[1], northsouth = is[2] || is[3];
    // (A dot was none on every side, and is so no more: "side" on all four. update: of a side that is written alone.)
    for (int i = 0; i < 4; ++i)
        if (sides[i] && !is[i] && !(i < 2 ? northsouth : eastwest)) *sides[i] = text("side");
}

void cauldron_rename(Tree& t, const Step&, Said&) {
    const Tree* const properties = get(t, "Properties");
    if (text_or(properties ? get(*properties, "level") : nullptr, "0") == "0")
        drop(t, "Properties");
    else
        set(t, "Name", text("minecraft:water_cauldron"));
}

// LegacyBlockPropertyRenameAndFix, of its two blocks
void creaking_heart_state(Tree& t, const Step&, Said&) {
    if (Tree* const properties = get(t, "Properties"))
        rename(*properties, "active", "creaking_heart_state",
               [](Tree& v) { v = text(text_or(&v) == "true" ? "awake" : "uprooted"); });
}
void test_block_mode(Tree& t, const Step&, Said&) {
    if (Tree* const properties = get(t, "Properties"))
        rename(*properties, "test_block_mode", "mode", [](Tree& v) {
            if (!is_text(&v)) v = text("");
        });
}

void block_state_field_names(Tree& t, const Step&, Said&) {
    rename(t, "Name", "id");
    rename(t, "Properties", "properties");
}

// ---------------------------------------------------------------------------- ExtraDataFixUtils

void fix_block_pos(Tree& pos) {
    const Tree *const x = get(pos, "X"), *const y = get(pos, "Y"), *const z = get(pos, "Z");
    if (is_number(x) && is_number(y) && is_number(z)) pos = of_ints({int_or(x, 0), int_or(y, 0), int_or(z, 0)});
}

void fix_inline_block_pos(Tree& t, sv x, sv y, sv z, sv to) {
    const Tree *const a = get(t, x), *const b = get(t, y), *const c = get(t, z);
    if (!is_number(a) || !is_number(b) || !is_number(c)) return;
    Tree pos = of_ints({int_or(a, 0), int_or(b, 0), int_or(c, 0)});
    drop(t, x);
    drop(t, y);
    drop(t, z);
    set(t, to, std::move(pos));
}

sv dye_color(i32 id) {
    static constexpr sv kColors[16] = {"white",      "orange", "magenta", "light_blue", "yellow", "lime",  "pink", "gray",
                                       "light_gray", "cyan",   "purple",  "blue",       "brown",  "green", "red",  "black"};
    return kColors[id >= 0 && id < 16 ? id : 0];
}

}  // namespace nbt::upgrade
