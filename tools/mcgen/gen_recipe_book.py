# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the recipes by their numbers, and how a client's recipe book shows them (docs/conventions/records.md, "The recipe book").

Emitted files:
  recipe_book.hpp   kRecipes: every recipe of the data pack, by its number (advancement_data.recipe_ids: its place among the ids,
                    sorted) - its id, which row of recipes.hpp it is, whether it is special, whether a client says it was
                    unlocked -, and kDisplays: what a book shows of it. The numbers the rows of recipes.hpp have.
  recipe_book.bin   the bytes of the displays: a RecipeDisplayEntry each, as `recipe_book_add` carries it.

A display's number is what a client calls it by (RecipeDisplayId): its place among the displays of all recipes, in the order of
their numbers - RecipeManager.unpackRecipeInfo walks them so, "nextDisplayId = result.size()", and the recipes lie in their
registry as ResourceManagerRegistryLoadTask registers them ("sorted(Map.Entry.comparingByKey())": by path). So are the groups'.

PORTED holds the classes this file, src/server/records/recipe_book.cpp, place_recipe.cpp and item/recipes.cpp (what is of PlacementInfo) are
ports of to the jar: a digest a class.
"""
from __future__ import annotations

import struct

import advancement_data
import gen_mobs
from gen_game import _str, _varint, shrink
from mcgen import die

_C = "net.minecraft.world.item.crafting."
PORTED = {
    _C + "RecipeManager": "ce18544d222c",
    _C + "RecipeMap": "56da03ebead6",
    _C + "PlacementInfo": "b18c5ee9e681",
    _C + "Ingredient": "1693c71fdaf0",
    _C + "CraftingRecipe": "78f8726d1003",
    _C + "NormalCraftingRecipe": "ae68ea4e03e9",
    _C + "CustomRecipe": "8ac951e3404a",
    _C + "ShapedRecipe": "0cb8ff9c456b",
    _C + "ShapelessRecipe": "d94854a84bfa",
    _C + "TransmuteRecipe": "50f8f1e7e139",
    _C + "DyeRecipe": "fd0daf302112",
    _C + "ImbueRecipe": "3d4ac9877f4d",
    _C + "SingleItemRecipe": "6bf755048fdb",
    _C + "AbstractCookingRecipe": "b71f543853aa",
    _C + "SmeltingRecipe": "26da4baedc55",
    _C + "BlastingRecipe": "5ff290408f15",
    _C + "SmokingRecipe": "6a37fa289bf6",
    _C + "CampfireCookingRecipe": "0de01aa0d10b",
    _C + "StonecutterRecipe": "1f12dc3e31a4",
    _C + "SmithingRecipe": "fdbc81ac9416",
    _C + "SmithingTransformRecipe": "e7e0c511a7d9",
    _C + "SmithingTrimRecipe": "261ec7b38544",
    _C + "BrewingRecipe": "b6ff077b8cba",
    _C + "display.RecipeDisplayEntry": "82a4b1a2c322",
    _C + "display.ShapedCraftingRecipeDisplay": "5033a552c4cb",
    _C + "display.ShapelessCraftingRecipeDisplay": "0a1f282ced51",
    _C + "display.FurnaceRecipeDisplay": "0396d1386e63",
    _C + "display.StonecutterRecipeDisplay": "6722fd2c2433",
    _C + "display.SmithingRecipeDisplay": "7ccb157ea80a",
    "net.minecraft.stats.ServerRecipeBook": "ac7f6f25ee6d",
    "net.minecraft.stats.RecipeBookSettings": "354b6ec62cad",
    "net.minecraft.recipebook.ServerPlaceRecipe": "d6847fdb7e10",
    "net.minecraft.recipebook.PlaceRecipeHelper": "83a5b7f24f41",
    "net.minecraft.world.entity.player.StackedContents": "cde1d2a81bf6",
    "net.minecraft.world.entity.player.StackedContents$RecipePicker": "d19f263e5609",
    "net.minecraft.world.entity.player.StackedItemContents": "26ca16e92cb9",
    "net.minecraft.world.inventory.RecipeCraftingHolder": "7c2438d5deb8",
    "net.minecraft.world.inventory.AbstractCraftingMenu": "27441cc6299f",
    "net.minecraft.world.inventory.AbstractFurnaceMenu$1": "dd353d3bff90",
    "net.minecraft.world.item.KnowledgeBookItem": "0beed7fd0740",
    "net.minecraft.server.commands.RecipeCommand": "f1c81df1eb98",
}
# The recipe serializers there are: which table of recipes.hpp (a Table) has the row, and the fields one has beside `type`.
_BOOK = {"group", "category", "show_notification"}
TYPES = {
    "minecraft:crafting_shaped": ("kCrafting", {"key", "pattern", "result"} | _BOOK),
    "minecraft:crafting_shapeless": ("kCrafting", {"ingredients", "result"} | _BOOK),
    "minecraft:crafting_transmute": ("kCrafting", {"input", "material", "material_count", "result", "add_material_count_to_result"} | _BOOK),
    "minecraft:crafting_dye": ("kCrafting", {"target", "dye", "result"} | _BOOK),
    "minecraft:crafting_imbue": ("kCrafting", {"source", "material", "result"} | _BOOK),
    "minecraft:smelting": ("kCooking", {"ingredient", "result", "experience", "cookingtime"} | _BOOK),
    "minecraft:blasting": ("kCooking", {"ingredient", "result", "experience", "cookingtime"} | _BOOK),
    "minecraft:smoking": ("kCooking", {"ingredient", "result", "experience", "cookingtime"} | _BOOK),
    "minecraft:campfire_cooking": ("kCooking", {"ingredient", "result", "experience", "cookingtime"} | _BOOK),
    "minecraft:stonecutting": ("kStonecutting", {"ingredient", "result", "show_notification"}),
    "minecraft:smithing_transform": ("kSmithing", {"template", "base", "addition", "result", "show_notification"}),
    "minecraft:smithing_trim": ("kSmithing", {"template", "base", "addition", "pattern", "show_notification"}),
}
# Those that are special (isSpecial: CustomRecipe's "return true", BrewingRecipe's): no book has them, and none is learnt.
SPECIAL = {"minecraft:brewing": "kBrewing", "minecraft:crafting_decorated_pot": "kCrafting"}
# CraftingRecipe.recipeBookCategory; SmeltingRecipe's and BlastingRecipe's (its FOOD and MISC are one).
CRAFTING_CATEGORY = {"building": "crafting_building_blocks", "redstone": "crafting_redstone", "equipment": "crafting_equipment",
                     "misc": "crafting_misc"}
COOKING = {     # type -> (furnaceIcon, category of the book -> RecipeBookCategories)
    "minecraft:smelting": ("furnace", {"blocks": "furnace_blocks", "food": "furnace_food", "misc": "furnace_misc"}),
    "minecraft:blasting": ("blast_furnace", {"blocks": "blast_furnace_blocks", "food": "blast_furnace_misc", "misc": "blast_furnace_misc"}),
    "minecraft:smoking": ("smoker", dict.fromkeys(("blocks", "food", "misc"), "smoker_food")),
    "minecraft:campfire_cooking": ("campfire", dict.fromkeys(("blocks", "food", "misc"), "campfire")),
}


class Displays:
    """The STREAM_CODECs of RecipeDisplay, SlotDisplay, Ingredient, and each recipe class's display()."""

    def __init__(self, recipes, static_regs: dict):
        def ids(reg: str) -> dict[str, int]:
            return {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs[f"minecraft:{reg}"]["entries"].items()}
        self.r = recipes                    # gen_game.Recipes: items, tags, components, patches
        self.shown, self.slots, self.categories = ids("recipe_display"), ids("slot_display"), ids("recipe_book_category")
        self.dye = recipes.comp_ids["minecraft:dye"]

    # ---- Ingredient, ItemStackTemplate
    def holders(self, ing, where: str) -> bytes:
        """ByteBufCodecs.holderSet over minecraft:item: 0 and the tag's name, or how many and one, and the items as they are listed."""
        self.r.ingredient_items(ing, where)     # (stops at what is no ingredient, and at one of nothing)
        if isinstance(ing, str) and ing.startswith("#"):
            return _varint(0) + _str(ing[1:])
        items = [ing] if isinstance(ing, str) else ing
        return _varint(len(items) + 1) + b"".join(_varint(self.r.item_ids[i]) for i in items)

    def stack(self, item: int, count: int, comps: dict | None, where: str) -> bytes:
        """ItemStackTemplate.STREAM_CODEC: the item, the count, DataComponentPatch.STREAM_CODEC - whose values, unlike the
        delimited form's (gen_game.Recipes.patch), have no length in front."""
        out = _varint(item) + _varint(count)
        if not comps:
            return out + b"\0\0"
        value = b""
        for name in sorted(comps):
            if name != "minecraft:suspicious_stew_effects":
                die(f"{where}: a recipe result with component {name}, which mcgen does not encode")
            value += _varint(self.r.comp_ids[name]) + _varint(len(comps[name]))
            for e in comps[name]:
                value += _varint(self.r.effect_ids[e["id"]]) + _varint(e.get("duration", 160))
        return out + _varint(len(comps)) + b"\0" + value

    # ---- SlotDisplay
    def slot(self, kind: str, body: bytes = b"") -> bytes:
        return _varint(self.slots[kind]) + body

    def item(self, name: str) -> bytes:
        return self.slot("item", _varint(self.r.item_ids["minecraft:" + name]))

    def ingredient(self, ing, where: str) -> bytes:
        """Ingredient.display: "new SlotDisplay.TagSlotDisplay(this.values)", a tag or not; none: SlotDisplay.Empty."""
        return self.slot("empty") if ing is None else self.slot("tag", self.holders(ing, where))

    def result(self, res, where: str, item: int | None = None, count: int | None = None) -> bytes:
        res = {"id": res} if isinstance(res, str) else res
        if set(res) - {"id", "count", "components"}:
            die(f"{where}: a result with {sorted(res)}")
        return self.slot("item_stack", self.stack(self.r.item_ids[res["id"]] if item is None else item,
                                                  res.get("count", 1) if count is None else count, res.get("components"), where))

    # ---- RecipeDisplay: what each class's display() makes
    def shapeless(self, slots: list[bytes], result: bytes) -> bytes:
        return (_varint(self.shown["crafting_shapeless"]) + _varint(len(slots)) + b"".join(slots) + result +
                self.item("crafting_table"))

    def shaped(self, w: int, h: int, slots: list[bytes], result: bytes) -> bytes:
        return (_varint(self.shown["crafting_shaped"]) + _varint(w) + _varint(h) + _varint(len(slots)) + b"".join(slots) + result +
                self.item("crafting_table"))

    def of(self, r: dict, where: str) -> tuple[list[bytes], str, list]:
        """Its displays, its RecipeBookCategories and PlacementInfo.ingredients."""
        kind = r["type"]
        if kind in COOKING:
            icon, categories = COOKING[kind]
            return ([_varint(self.shown["furnace"]) + self.ingredient(r["ingredient"], where) + self.slot("any_fuel") +
                     self.result(r["result"], where) + self.item(icon) + _varint(r["cookingtime"]) +
                     struct.pack(">f", r.get("experience", 0.0))], categories[r.get("category", "misc")], [r["ingredient"]])
        if kind == "minecraft:stonecutting":
            return ([_varint(self.shown["stonecutter"]) + self.ingredient(r["ingredient"], where) + self.result(r["result"], where) +
                     self.item("stonecutter")], "stonecutter", [r["ingredient"]])
        if kind.startswith("minecraft:smithing_"):
            parts = [r.get(k) for k in ("template", "base", "addition")]
            shown = [self.ingredient(p, where) for p in parts]
            if kind == "minecraft:smithing_transform":
                made = self.result(r["result"], where)
            else:   # SmithingTrimDemoSlotDisplay(base, material, pattern): the pattern as a Holder, its id and one
                made = self.slot("smithing_trim", shown[1] + shown[2] + _varint(self.r.synced["trim_pattern"][r["pattern"]] + 1))
            return ([_varint(self.shown["smithing"]) + b"".join(shown) + made + self.item("smithing_table")], "smithing",
                    [p for p in parts if p is not None])
        category = CRAFTING_CATEGORY[r.get("category", "misc")]
        if kind == "minecraft:crafting_shaped":
            rows = shrink(r["pattern"])
            if {c for row in rows for c in row if c != " "} != set(r["key"]):
                die(f"{where}: symbols that are not used, or not defined")
            cells = [None if c == " " else r["key"][c] for row in rows for c in row]
            return ([self.shaped(len(rows[0]), len(rows), [self.ingredient(c, where) for c in cells], self.result(r["result"], where))],
                    category, [c for c in cells if c is not None])
        if kind == "minecraft:crafting_shapeless":
            return ([self.shapeless([self.ingredient(i, where) for i in r["ingredients"]], self.result(r["result"], where))], category,
                    r["ingredients"])
        if kind == "minecraft:crafting_transmute":
            # one display for each number of the material that may be used (display), and what is asked for is the most of it
            # (createPlacementInfo: "Collections.nCopies(maxMaterialCount, material)")
            n = r.get("material_count", 1)
            n = {"min": n, "max": n} if isinstance(n, int) else n
            lo, hi = n.get("min", 1), n.get("max", 8)
            res = {"id": r["result"]} if isinstance(r["result"], str) else r["result"]
            displays = []
            for material in range(lo, hi + 1):
                size = res.get("count", 1) + (material if r.get("add_material_count_to_result") else 0)     # computeResultSize
                if "id" in res:
                    made = self.result(res, where, count=size)
                else:   # resultDisplay: the input's own items, one after the other
                    items = r["input"]
                    if isinstance(items, str) and items.startswith("#"):
                        own = self.r.item_tags[items[1:]]       # HolderSet.stream: the tag's own order
                    else:
                        own = [self.r.item_ids[i] for i in ([items] if isinstance(items, str) else items)]
                    made = self.slot("composite", _varint(len(own)) + b"".join(self.result(res, where, item=i, count=size) for i in own))
                displays.append(self.shapeless([self.ingredient(r["input"], where)] + [self.ingredient(r["material"], where)] * material, made))
            return displays, category, [r["input"]] + [r["material"]] * hi
        if kind == "minecraft:crafting_dye":
            target = self.ingredient(r["target"], where)
            dyes = self.slot("only_with_component", self.ingredient(r["dye"], where) + _varint(self.dye))
            return [self.shapeless([target, dyes], self.slot("dyed", dyes + target))], category, [r["target"], r["dye"]]
        if kind == "minecraft:crafting_imbue":
            material, source = self.ingredient(r["material"], where), self.slot("with_any_potion", self.ingredient(r["source"], where))
            return ([self.shaped(3, 3, [material] * 4 + [source] + [material] * 4,
                                 self.slot("with_any_potion", self.result(r["result"], where)))], category,
                    [r["material"]] * 4 + [r["source"]] + [r["material"]] * 4)
        die(f"{where}: a recipe of the type {kind}, whose display() gen_recipe_book.py does not know: read its class in the jar")


def emit(hdr: str, version: str, recipes, static_regs: dict) -> dict:
    wrong = {cls: now for cls, want in PORTED.items() if (now := gen_mobs._digest(version, cls)) != want}
    if wrong:
        die("the recipe book's classes are other than the port was written against - read them, change what gen_recipe_book.py says, "
            "then gen_recipe_book.PORTED:\n" + "\n".join(f'    "{cls}": "{now}",' for cls, now in wrong.items()))
    b = recipes.built
    rows = {}       # name -> (Table, its row there)
    for table, key in (("kCrafting", "crafting"), ("kCooking", "cooking"), ("kStonecutting", "stonecutting"), ("kSmithing", "smithing")):
        rows |= {row[0]: (table, i) for i, row in enumerate(b[key])}
    raw = dict(recipes.raw)
    ids = advancement_data.recipe_ids(version)
    if ids != ["minecraft:" + n for n in sorted(raw)]:
        die("the recipes' numbers are not their places in the order the tables are in")

    d = Displays(recipes, static_regs)
    blob = bytearray()
    out, displays = [], []      # rows of kRecipes, of kDisplays
    groups: dict[str, int] = {}
    numbers: dict[str, list[int]] = {t: [0] * len(b[k]) for t, k in (("kCrafting", "crafting"), ("kCooking", "cooking"),
                                                                      ("kStonecutting", "stonecutting"), ("kSmithing", "smithing"))}
    for number, rid in enumerate(ids):
        name, r, where = rid[10:], raw[rid[10:]], f"recipe {rid}"
        first = len(displays)
        kind = r["type"]
        table = SPECIAL.get(kind) or ("kCrafting" if kind.startswith("minecraft:crafting_special_") else None)
        flags = "kSpecial"
        if table is None:
            if kind not in TYPES or set(r) - {"type"} - TYPES[kind][1]:
                die(f"{where}: {kind} with {sorted(r)}: read its class, then gen_recipe_book.TYPES")
            table = TYPES[kind][0]
            flags = "kNotify" if r.get("show_notification", True) else "0"
            shown, category, asked = d.of(r, where)
            # (StonecutterRecipe.group and SimpleSmithingRecipe.group are "", and neither has the field)
            group = groups.setdefault(r["group"], len(groups)) if r.get("group") else None
            behind = (_varint(0 if group is None else group + 1) + _varint(d.categories[category]) +       # OPTIONAL_VAR_INT
                      b"\1" + _varint(len(asked)) + b"".join(d.holders(i, where) for i in asked))
            for s in shown:
                head = _varint(len(displays))
                displays.append((len(blob), len(head) + len(s) + len(behind), len(head), len(s), number))
                blob += head + s + behind
        if table != "kBrewing":
            if rows[name][0] != table:
                die(f"{where}: a row of {rows[name][0]}, not of {table}")
            numbers[table][rows[name][1]] = number
        row = 0xFFFF if table == "kBrewing" else rows[name][1]
        out.append(f'    {{"{rid}", {table}, {flags}, {len(displays) - first}, {row}, {first}}},\n')
    if len(displays) >= 0xFFFF or max(size for _, size, *_ in displays) >= 0xFFFF:
        die("a display's number or its size does not fit kDisplays")
    o = [hdr, "\n// The recipes of the data pack by their numbers, and what a recipe book shows of each (tools/mcgen/gen_recipe_book.py;\n"
         "// docs/conventions/records.md). Include from exactly one .cpp (server/records/recipe_book.cpp).\n"
         "namespace proto::gen::recipe_book {\n\n"
         "enum Table : unsigned char { kCrafting, kCooking, kStonecutting, kSmithing, kBrewing };  // of recipes.hpp\n"
         "enum Flag : unsigned char {\n"
         "    kSpecial = 1,  // Recipe.isSpecial: it is not learnt, and no book shows it\n"
         "    kNotify = 2,   // Recipe.showNotification: a client says that it was unlocked\n};\n"
         "struct Recipe {\n    const char* id;\n    unsigned char table, flags;\n    unsigned short displays;  // how many a book shows...\n"
         "    unsigned short row;       // of its table; kBrewing: 0xFFFF\n"
         "    unsigned short display;   // ...from this one on\n};\n"
         f"inline constexpr unsigned kCount = {len(out)};\n"
         "inline constexpr Recipe kRecipes[kCount] = {\n", *out,
         "};\n\n// RecipeDisplayId.index -> its RecipeDisplayEntry in kBytes, and within that the RecipeDisplay alone (what a ghost is).\n"
         "struct Display {\n    unsigned at;\n    unsigned short size;\n    unsigned short shown_at, shown_size;\n    unsigned short recipe;  // whose it is\n};\n"
         f"inline constexpr unsigned kDisplayCount = {len(displays)};\n"
         "inline constexpr Display kDisplays[kDisplayCount] = {\n"]
    o += [f"    {{{', '.join(map(str, row))}}},\n" for row in displays]
    o.append("};\ninline constexpr unsigned char kBytes[] = {\n#embed \"recipe_book.bin\"\n};\n\n"
             "// The number of each row of recipes.hpp's tables.\n")
    for table, of in numbers.items():
        o.append(f"inline constexpr unsigned short {table}Numbers[{len(of)}] = {{\n    " + ", ".join(map(str, of)) + "\n};\n")
    o.append("\n}  // namespace proto::gen::recipe_book\n")
    return {"recipe_book.hpp": "".join(o), "recipe_book.bin": bytes(blob)}
