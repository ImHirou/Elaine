// SPDX-License-Identifier: GPL-3.0-or-later
// What the jar's loot tables put into a container: LootTable.fill of every table of the type `chest`, for a
// run of seeds - the golden data of tests/unit/loot_test.cpp (`mcgen.py worldgen golden`, the file `loot`).
//
// A table is run as RandomizableContainer.unpackLootTable runs it, by a source made of the seed
// (LootContext.Builder.withOptionalRandomSeed), into a container of 27 empty slots - but without a place:
// there is no ORIGIN among its parameters, so a LocationCheck does not hold and an ExplorationMapFunction leaves
// its stack alone (which a table then throws away). What a table does at a place is the live probe's to hold.
// LootTable.fill itself asks the server for its registries; its four steps are called one by one here, by a
// context put together by hand.
//
// A record is the table's name and, per seed, a number made of the 27 slots as text - each stack as the tag
// ItemStack.CODEC writes, printed (Tag.toString: the keys of a compound in their order, so the enchantments
// of a stack too, which the game holds in a map by identity). WORLDGEN_TEXTS=<dir> writes the texts
// themselves to <dir>/loot.txt, for whoever looks for where two sides part.
import java.io.PrintWriter;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

import net.minecraft.core.HolderGetter;
import net.minecraft.core.HolderLookup;
import net.minecraft.core.registries.Registries;
import net.minecraft.nbt.NbtOps;
import net.minecraft.util.RandomSource;
import net.minecraft.util.context.ContextMap;
import net.minecraft.world.Container;
import net.minecraft.world.SimpleContainer;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.level.storage.loot.LootContext;
import net.minecraft.world.level.storage.loot.LootParams;
import net.minecraft.world.level.storage.loot.LootTable;
import net.minecraft.world.level.storage.loot.parameters.LootContextParamSets;

final class WorldgenLoot {
    private WorldgenLoot() {}

    static final int SEEDS = 150;
    static final int SLOTS = 27;

    static long fnv(long h, String s) {
        for (byte b : s.getBytes(StandardCharsets.UTF_8)) h = (h ^ (b & 0xFF)) * 0x100000001B3L;
        return h;
    }

    static int golden(Path file, WorldgenRef.World world) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("LOOTCH01");
        HolderLookup.Provider lookup = WorldgenRef.env.resources().fullRegistries().lookup();
        WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(world);
        Constructor<ContextMap> noParams = ContextMap.class.getDeclaredConstructor(Map.class);
        noParams.setAccessible(true);
        LootParams params = new LootParams(stand.level, noParams.newInstance(new java.util.IdentityHashMap<>()), Map.of(), 0.0f);
        Constructor<LootContext> context = LootContext.class.getDeclaredConstructor(LootParams.class, RandomSource.class, HolderGetter.Provider.class);
        context.setAccessible(true);
        Method items = LootTable.class.getDeclaredMethod("getRandomItems", LootContext.class);
        Method slots = LootTable.class.getDeclaredMethod("getAvailableSlots", Container.class, RandomSource.class);
        Method split = LootTable.class.getDeclaredMethod("shuffleAndSplitItems", it.unimi.dsi.fastutil.objects.ObjectArrayList.class, int.class, RandomSource.class);
        for (Method m : List.of(items, slots, split)) m.setAccessible(true);
        var ops = world.registries().createSerializationContext(NbtOps.INSTANCE);

        Map<String, LootTable> tables = new TreeMap<>();
        lookup.lookupOrThrow(Registries.LOOT_TABLE).listElements().forEach(h -> {
            if (h.value().getParamSet() == LootContextParamSets.CHEST) tables.put(h.key().identifier().toString(), h.value());
        });
        String texts = System.getenv("WORLDGEN_TEXTS");
        PrintWriter text = texts == null ? null : new PrintWriter(Path.of(texts).resolve("loot.txt").toFile(), StandardCharsets.UTF_8);
        o.i32(tables.size());
        java.util.Random seeds = new java.util.Random(20261206L);
        for (Map.Entry<String, LootTable> e : tables.entrySet()) {
            o.str(e.getKey());
            o.i32(SEEDS);
            for (int k = 0; k < SEEDS; ++k) {
                long seed = seeds.nextLong();
                if (seed == 0) seed = 1;  // (0 is "no seed": the world's sequence)
                SimpleContainer container = new SimpleContainer(SLOTS);
                LootContext ctx = context.newInstance(params, RandomSource.create(seed), lookup);
                // ---- LootTable.fill
                @SuppressWarnings("unchecked")
                it.unimi.dsi.fastutil.objects.ObjectArrayList<ItemStack> made =
                    (it.unimi.dsi.fastutil.objects.ObjectArrayList<ItemStack>) items.invoke(e.getValue(), ctx);
                RandomSource random = ctx.getRandom();
                @SuppressWarnings("unchecked")
                List<Integer> available = (List<Integer>) slots.invoke(e.getValue(), container, random);
                split.invoke(e.getValue(), made, available.size(), random);
                for (ItemStack stack : made) {
                    if (available.isEmpty()) break;
                    container.setItem(available.remove(available.size() - 1), stack.isEmpty() ? ItemStack.EMPTY : stack);
                }
                long h = 0xCBF29CE484222325L;
                for (int slot = 0; slot < SLOTS; ++slot) {
                    ItemStack stack = container.getItem(slot);
                    if (stack.isEmpty()) continue;
                    String line = slot + ":" + ItemStack.CODEC.encodeStart(ops, stack).getOrThrow() + "\n";
                    h = fnv(h, line);
                    if (text != null) text.print(e.getKey() + " " + seed + " " + line);
                }
                o.i64(seed);
                o.i64(h);
            }
        }
        if (text != null) text.close();
        return o.save(file);
    }
}
