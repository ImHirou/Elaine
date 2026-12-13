// SPDX-License-Identifier: GPL-3.0-or-later
// What the jar's loot tables put into a container: LootTable.fill of every table of the type `chest`, for a
// run of seeds - the golden data of tests/unit/chest_loot_test.cpp (`mcgen.py worldgen golden`, the file `loot`).
// ...and of the type `archaeology`, the tables of what a brush brings out: the game takes one stack of what such
// a table makes and fills nothing with it, but the generator makes a row of each beside the containers'
// (gen_mining.CONTAINER_TYPES), and run this way a row is held to its table like any other.
//
// A table is run as RandomizableContainer.unpackLootTable runs it, by a source made of the seed
// (LootContext.Builder.withOptionalRandomSeed), into a container of 27 empty slots - but without a place:
// there is no ORIGIN among its parameters, so a LocationCheck does not hold and an ExplorationMapFunction leaves
// its stack alone (which a table then throws away). What a table does at a place is the live probe's to hold.
// LootTable.fill itself asks the server for its registries; its four steps are called one by one here, by a
// context put together by hand.
//
// After those, for the world of one seed: every table run twice by the world's sequence of its name, as a
// container without a seed is filled.
//
// A record is the table's name and, per seed, a number made of the 27 slots as text - each stack as the tag
// ItemStack.CODEC writes, printed (Tag.toString: the keys of a compound in their order, so the enchantments
// of a stack too, which the game holds in a map by identity). WORLDGEN_TEXTS=<dir> writes the texts
// themselves to <dir>/loot.txt, for whoever looks for where two sides part - and with
// WORLDGEN_LOOT_AT="<table> <seed>" what that table makes by that seed as well.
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

    /** LootTable.fill of a new container, and the number made of its slots. */
    static long fill(LootTable table, LootContext ctx, Method items, Method slots, Method split, com.mojang.serialization.DynamicOps<net.minecraft.nbt.Tag> ops,
                     PrintWriter text, String what) throws Exception {
        SimpleContainer container = new SimpleContainer(SLOTS);
        @SuppressWarnings("unchecked")
        it.unimi.dsi.fastutil.objects.ObjectArrayList<ItemStack> made = (it.unimi.dsi.fastutil.objects.ObjectArrayList<ItemStack>) items.invoke(table, ctx);
        RandomSource random = ctx.getRandom();
        @SuppressWarnings("unchecked")
        List<Integer> available = (List<Integer>) slots.invoke(table, container, random);
        split.invoke(table, made, available.size(), random);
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
            if (text != null) text.print(what + " " + line);
        }
        return h;
    }

    static int golden(Path file, WorldgenRef.World world) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("LOOTCH02");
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
            if (h.value().getParamSet() == LootContextParamSets.CHEST || h.value().getParamSet() == LootContextParamSets.ARCHAEOLOGY)
                tables.put(h.key().identifier().toString(), h.value());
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
                o.i64(seed);
                o.i64(fill(e.getValue(), context.newInstance(params, RandomSource.create(seed), lookup), items, slots, split, ops, text,
                    e.getKey() + " " + seed));
            }
        }
        // A container without a seed draws from the world's sequence of its table (MinecraftServer.getRandomSequence:
        // RandomSequences.get(key, the world's seed)), and the next one goes on where it stopped: two in a row.
        o.i64(world.seed());
        for (Map.Entry<String, LootTable> e : tables.entrySet()) {
            RandomSource sequence = new net.minecraft.world.RandomSequence(world.seed(), net.minecraft.resources.Identifier.parse(e.getKey())).random();
            for (int k = 0; k < 2; ++k)
                o.i64(fill(e.getValue(), context.newInstance(params, sequence, lookup), items, slots, split, ops, text, e.getKey() + " sequence"));
        }
        // WORLDGEN_LOOT_AT="<table> <seed>" (with WORLDGEN_TEXTS): that table by that seed too, into the texts only -
        // what a test of a container that generation made is given to expect.
        String at = System.getenv("WORLDGEN_LOOT_AT");
        if (at != null && text != null) {
            String[] asked = at.trim().split(" ");
            fill(tables.get(asked[0]), context.newInstance(params, RandomSource.create(Long.parseLong(asked[1])), lookup), items, slots, split, ops, text,
                asked[0] + " asked " + asked[1]);
        }
        if (text != null) text.close();
        return o.save(file);
    }
}
