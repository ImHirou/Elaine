// SPDX-License-Identifier: GPL-3.0-or-later
// mcgen worldgen_packs: what vanilla makes of worlds that data packs have a say in - the golden scripts that the reader of those
// packs (server/packs/read/generation.cpp), its compiler (worldgen/compile.cpp) and the generator are held to.
//
//   WorldgenPacks <out dir> <name>[:<part>,<part>...]=<pack> ...
//
// A part is one of `worlds` (what follows), `order` and `structures` (what others ask of the same game, below); of a pack that names
// none the first two are made. A pack is a folder, a zip, or one JSON file that maps the paths of a pack to what stands in them (tests/unit/data
// /worldgen_pack.json); "<name>=" alone is no pack: the jar's own files. Of each, <out dir>/<name>.bin is written:
//
//   functions   every density function of the pack's own namespaces, compiled by two of its worlds: values at places, volumes of
//               several shapes, and a row of questions put to one context, whose caches answer some of them
//   worlds      every dimension of the world preset "normal" and of the pack's `dimension/`, and every noise settings that none of
//               those goes by (with the overworld's biomes, in the overworld's heights): where it begins, how high the ground is in
//               some columns, and chunks as the `terrain` status leaves them step by step
//
// What others ask: `order`, <name>.order.json: the order of the features of each world's biomes (WorldgenOrder.java); `structures`,
// <name>.structures.bin: what the jigsaw structures of a pack come to (WorldgenPackStructures.java); and always of the jar alone
// blocks.bin, where every block can stay and what becomes of it beside another (WorldgenBlocks.java).
//
// It loads the game as GameData does, with the pack behind the game's own: no world, no server, no network. A pack is read as
// data and nothing of it is run. Vanilla refuses some: then the file says so, and why.
//
// It is run seldom, and by hand: so what goes wrong with one function, one world or one pack is written into the file in its place
// and costs nothing else, and nothing that goes wrong is lost on another thread. What a pack asks for may take for ever: it has
// PACK_TIME, and what is not made by then is written as that.

import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import java.io.IOException;
import java.io.PrintStream;
import java.lang.reflect.Method;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.IdentityHashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Optional;
import java.util.Random;
import java.util.Set;
import java.util.function.Supplier;
import java.util.stream.Stream;
import net.minecraft.SharedConstants;
import net.minecraft.commands.Commands;
import net.minecraft.core.Holder;
import net.minecraft.core.LayeredRegistryAccess;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.registries.Registries;
import net.minecraft.resources.ResourceKey;
import net.minecraft.server.Bootstrap;
import net.minecraft.server.RegistryLayer;
import net.minecraft.server.WorldLoader;
import net.minecraft.server.level.WorldGenRegion;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.repository.FolderRepositorySource;
import net.minecraft.server.packs.repository.PackRepository;
import net.minecraft.server.packs.repository.PackSource;
import net.minecraft.server.packs.repository.ServerPacksSource;
import net.minecraft.server.permissions.LevelBasedPermissionSet;
import net.minecraft.util.Util;
import net.minecraft.world.flag.FeatureFlags;
import net.minecraft.world.level.ChunkPos;
import net.minecraft.world.level.DataPackConfig;
import net.minecraft.world.level.LevelHeightAccessor;
import net.minecraft.world.level.WorldDataConfiguration;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.biome.BiomeManager;
import net.minecraft.world.level.biome.BiomeSource;
import net.minecraft.world.level.biome.MultiNoiseBiomeSource;
import net.minecraft.world.level.biome.MultiNoiseBiomeSourceParameterLists;
import net.minecraft.world.level.biome.TheEndBiomeSource;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.chunk.ChunkAccess;
import net.minecraft.world.level.chunk.ChunkGenerator;
import net.minecraft.world.level.chunk.LevelChunkSection;
import net.minecraft.world.level.chunk.PalettedContainerFactory;
import net.minecraft.world.level.chunk.ProtoChunk;
import net.minecraft.world.level.chunk.UpgradeData;
import net.minecraft.world.level.chunk.status.ChunkStatus;
import net.minecraft.world.level.dimension.DimensionType;
import net.minecraft.world.level.dimension.LevelStem;
import net.minecraft.world.level.levelgen.Aquifer;
import net.minecraft.world.level.levelgen.Beardifier;
import net.minecraft.world.level.levelgen.Heightmap;
import net.minecraft.world.level.levelgen.NoiseBasedChunkGenerator;
import net.minecraft.world.level.levelgen.NoiseChunk;
import net.minecraft.world.level.levelgen.NoiseGeneratorSettings;
import net.minecraft.world.level.levelgen.NoiseSettings;
import net.minecraft.world.level.levelgen.RandomState;
import net.minecraft.world.level.levelgen.blending.Blender;
import net.minecraft.world.level.levelgen.densityfunction.DensityBuffer;
import net.minecraft.world.level.levelgen.densityfunction.DensityFunction;
import net.minecraft.world.level.levelgen.densityfunction.DensitySampler;
import net.minecraft.world.level.levelgen.densityfunction.DensityVolume;
import net.minecraft.world.level.levelgen.densityfunction.SamplerContext;
import net.minecraft.world.level.levelgen.material.rule.MaterialRule;
import net.minecraft.world.level.levelgen.presets.WorldPresets;
import net.minecraft.world.level.validation.DirectoryValidator;

public final class WorldgenPacks {
    static final long SEED = 20261227L;
    /** How long the functions and the worlds of one pack may take, from when it is loaded. */
    static final long PACK_TIME = 180_000_000_000L;
    /** ...how long the order of its features may, and all of the packs together: no other is begun after that. */
    static final long ORDER_TIME = 60_000_000_000L, ALL_TIME = 3600_000_000_000L;
    static final int POINTS = 20, QUESTIONS = 24, ROOT_POINTS = 6, COLUMNS = 6, CHUNKS = 12;

    /** One world to be made: a generator in a level of these heights. */
    record Generator(String name, NoiseBasedChunkGenerator generator, LevelHeightAccessor level) {}

    record Loaded(RegistryAccess registries, RegistryAccess dimensions) {}

    // ------------------------------------------------------------------------------- what may go wrong

    interface Body {
        void run() throws Throwable;
    }

    /** What is at the bottom of it. */
    static Throwable root(Throwable t) {
        while (t.getCause() != null && t.getCause() != t) t = t.getCause();
        return t;
    }

    /**
     * Runs `body` on a thread of its own, for as long as till `deadline`: what it throws, whatever it is, is thrown here. One that
     * is not done by then is left behind (Java has no way to end it; it is a daemon, and `main` ends the JVM).
     */
    static void apart(String name, long deadline, Body body) throws Throwable {
        Throwable[] failed = new Throwable[1];
        Thread t = new Thread(null, () -> {
            try {
                body.run();
            } catch (Throwable e) {
                failed[0] = e;
            }
        }, name, 64L << 20);
        t.setDaemon(true);
        t.start();
        t.join(Math.max((deadline - System.nanoTime()) / 1_000_000, 1));
        if (t.isAlive()) throw new java.util.concurrent.TimeoutException("not made: time");
        if (failed[0] != null) throw failed[0];
    }

    /** A thread that has searched for no biome before (Climate.RTree remembers a thread's last answer): WorldgenGolden.fresh, which keeps an Exception alone. */
    static void fresh(Body body) throws Throwable {
        apart("fresh", System.nanoTime() + PACK_TIME, body);
    }

    static void inTime(long deadline) throws java.util.concurrent.TimeoutException {
        if (System.nanoTime() > deadline) throw new java.util.concurrent.TimeoutException("not made: time");
    }

    // ------------------------------------------------------------------------------- the pack

    /** The pack as a folder within `into`, which FolderRepositorySource takes for one. */
    static void lay(Path pack, Path into) throws IOException {
        if (Files.isDirectory(pack)) {
            try (Stream<Path> all = Files.walk(pack)) {
                for (Path p : all.toList()) {
                    Path to = into.resolve("pack").resolve(pack.relativize(p).toString());
                    if (Files.isDirectory(p)) Files.createDirectories(to);
                    else Files.copy(p, to);
                }
            }
        } else if (pack.toString().endsWith(".json")) {
            JsonObject files = JsonParser.parseString(Files.readString(pack)).getAsJsonObject();
            for (Map.Entry<String, JsonElement> e : files.entrySet()) {
                Path to = into.resolve("pack").resolve(e.getKey()).normalize();
                if (!to.startsWith(into)) throw new IOException("a path that leads out of the pack: " + e.getKey());
                Files.createDirectories(to.getParent());
                Files.writeString(to, e.getValue().toString());
            }
        } else {
            Files.copy(pack, into.resolve("pack.zip"));
        }
    }

    static Loaded load(Path packs, boolean wanted) throws Exception {
        DirectoryValidator any = new DirectoryValidator(path -> true);
        PackRepository repository = new PackRepository(new ServerPacksSource(any), new FolderRepositorySource(packs, PackType.SERVER_DATA, PackSource.WORLD, any));
        repository.reload();
        List<String> on = new ArrayList<>(List.of("vanilla"));
        for (String id : repository.getAvailableIds()) if (id.startsWith("file/")) on.add(id);
        // (One that the repository does not list - a pack.mcmeta it cannot read, or none - would be the jar alone under the pack's name.)
        if (wanted && on.size() != 2) throw new IllegalStateException("the game's repository does not take it for a pack: it lists " + repository.getAvailableIds());
        WorldDataConfiguration data = new WorldDataConfiguration(new DataPackConfig(on, List.of()), FeatureFlags.DEFAULT_FLAGS);
        WorldLoader.InitConfig init = new WorldLoader.InitConfig(new WorldLoader.PackConfig(repository, data, false, true),
            Commands.CommandSelection.DEDICATED, LevelBasedPermissionSet.OWNER);
        return Util.blockUntilDone(executor -> WorldLoader.load(init,
            context -> new WorldLoader.DataLoadOutput<>(context.datapackDimensions(), context.datapackDimensions()),
            (resourceManager, resources, layers, cookie) -> {
                resourceManager.close();
                return new Loaded(((LayeredRegistryAccess<RegistryLayer>) layers).compositeAccess(), cookie);
            }, Util.backgroundExecutor(), executor)).get();
    }

    // ------------------------------------------------------------------------------- functions

    /** A float as it is written: every NaN is one. */
    static int bits(float v) {
        return Float.floatToIntBits(v);
    }

    static final int[][] SHAPES = {
        // size x, y, z; step x, y, z
        {3, 7, 2, 1, 1, 1}, {3, 4, 3, 4, 8, 4}, {4, 1, 4, 4, 1, 4}, {2, 5, 3, 2, 3, 5}, {1, 24, 1, 1, 1, 1}, {5, 1, 5, 1, 1, 1}, {1, 1, 1, 1, 1, 1}, {2, 3, 2, 16, 16, 16}};

    static long volume(DensitySampler sampler, SamplerContext context, int[] shape, int x, int y, int z) {
        DensityVolume v = new DensityVolume(shape[0], shape[1], shape[2], x, y, z, shape[3], shape[4], shape[5]);
        long h = 0xcbf29ce484222325L;
        try (var buffer = context.acquireBuffer(v)) {
            sampler.sampleVolume(context, buffer, v);
            for (int i = 0; i < ((DensityBuffer) buffer).size(); ++i) h = WorldgenGolden.fnv(h, bits(((DensityBuffer) buffer).get(i)));
        }
        return h;
    }

    static int[] place(Random script, int far) {
        return new int[] {script.nextInt(2 * far) - far, script.nextInt(420) - 90, script.nextInt(2 * far) - far};
    }

    static void function(WorldgenGolden.Out o, DensitySampler sampler, Random script) {
        for (int n = 0; n < POINTS; ++n) {
            int[] at = place(script, n < 4 ? 40 : n < 16 ? 30000 : 29999000);
            for (int v : at) o.i32(v);
            o.i32(bits(sampler.sampleValue(SamplerContext.EMPTY_UNCACHED, at[0], at[1], at[2])));
        }
        for (int[] shape : SHAPES) {
            int[] at = place(script, 5000);
            for (int v : at) o.i32(v);
            o.i64(volume(sampler, SamplerContext.builder().enableCaches().build(), shape, at[0], at[1], at[2]));
        }
        // One context, asked again and again about one spot: what it answers hangs on what it was asked before.
        SamplerContext context = SamplerContext.builder().enableCaches().build();
        int[] spot = place(script, 5000);
        for (int v : spot) o.i32(v);
        for (int n = 0; n < QUESTIONS; ++n) {
            int dx = script.nextInt(9) - 4, dy = script.nextInt(9) - 4, dz = script.nextInt(9) - 4, kind = script.nextInt(3) == 0 ? script.nextInt(SHAPES.length) : -1;
            if (script.nextInt(3) == 0) {  // (on a corner of a cell of four and eight, as often as not)
                dx = Math.floorDiv(spot[0] + dx, 4) * 4 - spot[0];
                dy = Math.floorDiv(spot[1] + dy, 8) * 8 - spot[1];
                dz = Math.floorDiv(spot[2] + dz, 4) * 4 - spot[2];
            }
            o.u8(kind + 1);
            o.u8(dx + 16);
            o.u8(dy + 16);
            o.u8(dz + 16);
            int x = spot[0] + dx, y = spot[1] + dy, z = spot[2] + dz;
            if (kind < 0) o.i64(bits(sampler.sampleValue(context, x, y, z)) & 0xFFFFFFFFL);
            else o.i64(volume(sampler, context, SHAPES[kind], x, y, z));
        }
    }

    static void functions(WorldgenGolden.Out o, RegistryAccess registries, List<Generator> worlds, long deadline) throws Exception {
        var registry = registries.lookupOrThrow(Registries.DENSITY_FUNCTION);
        List<Holder.Reference<DensityFunction>> own = registry.listElements().filter(h -> !h.key().identifier().getNamespace().equals("minecraft"))
            .sorted(Comparator.comparing(h -> h.key().identifier().toString())).toList();
        List<Generator> by = new ArrayList<>();
        // (Two of its worlds: one of either source of random numbers, where there is one.)
        for (boolean legacy : new boolean[] {false, true})
            worlds.stream().filter(w -> w.generator().generatorSettings().value().useLegacyRandomSource() == legacy).reduce((a, b) -> b).ifPresent(by::add);
        o.i32(own.isEmpty() ? 0 : by.size());
        for (Generator w : own.isEmpty() ? List.<Generator>of() : by) {
            RandomState state = RandomState.create(registries.lookupOrThrow(Registries.NOISE), SEED, w.generator().generatorSettings().value());
            o.u8(w.generator().generatorSettings().value().useLegacyRandomSource() ? 1 : 0);
            o.i32(own.size());
            for (Holder.Reference<DensityFunction> f : own) {
                String name = f.key().identifier().toString();
                Random script = new Random(name.hashCode() + SEED);
                o.str(name);
                WorldgenGolden.Out of = new WorldgenGolden.Out();
                String wrong = "";
                inTime(deadline);
                try {
                    function(of, state.getSampler(f.value()), script);
                } catch (Throwable e) {
                    wrong = String.valueOf(root(e));
                }
                o.str(wrong);
                if (wrong.isEmpty()) {
                    byte[] bytes = of.bytes();
                    o.i32(bytes.length);
                    for (byte b : bytes) o.u8(b);
                }
            }
        }
    }

    // ------------------------------------------------------------------------------- worlds

    static List<Generator> worlds(Loaded loaded) {
        Map<String, LevelStem> stems = new LinkedHashMap<>();
        loaded.registries().lookupOrThrow(Registries.WORLD_PRESET).getOrThrow(WorldPresets.NORMAL).value().createWorldDimensions().dimensions()
            .forEach((key, stem) -> stems.put(key.identifier().toString(), stem));
        loaded.dimensions().lookup(Registries.LEVEL_STEM).ifPresent(own -> own.listElements().sorted(Comparator.comparing(h -> h.key().identifier().toString()))
            .forEach(h -> stems.put(h.key().identifier().toString(), h.value())));
        List<Generator> out = new ArrayList<>();
        Set<Object> gone = new HashSet<>();
        stems.forEach((name, stem) -> {
            if (!(stem.generator() instanceof NoiseBasedChunkGenerator g)) return;
            DimensionType type = stem.type().value();
            g.generatorSettings().unwrapKey().ifPresent(gone::add);
            out.add(new Generator(name, g, LevelHeightAccessor.create(type.minY(), type.height())));
        });
        var lists = loaded.registries().lookupOrThrow(Registries.MULTI_NOISE_BIOME_SOURCE_PARAMETER_LIST);
        BiomeSource overworld = MultiNoiseBiomeSource.createFromPreset(lists.getOrThrow(MultiNoiseBiomeSourceParameterLists.OVERWORLD));
        loaded.registries().lookupOrThrow(Registries.NOISE_SETTINGS).listElements().sorted(Comparator.comparing(h -> h.key().identifier().toString())).forEach(h -> {
            if (!gone.contains(h.key())) out.add(new Generator("settings " + h.key().identifier(), new NoiseBasedChunkGenerator(overworld, h), LevelHeightAccessor.create(-64, 384)));
        });
        return out;
    }

    static <T> boolean own(RegistryAccess registries, ResourceKey<T> key) {
        return registries.lookupOrThrow(key.registryKey()).registrationInfo(key).flatMap(info -> info.knownPackInfo()).isPresent();
    }

    /** Whether nothing that is reached from `v` is of a pack: every entry of a registry on the way, what it holds, and what is named by its key alone. */
    static boolean own(RegistryAccess registries, Object v, IdentityHashMap<Object, Boolean> seen) throws Exception {
        if (v == null || v instanceof String || v instanceof Number || v instanceof Boolean || v instanceof Enum<?> || v instanceof BlockState) return true;
        if (seen.put(v, true) != null) return true;
        if (v instanceof ResourceKey<?> key) return own(registries, key);
        if (v instanceof Holder<?> h) {
            var key = h.unwrapKey();
            return (key.isEmpty() || own(registries, key.get())) && own(registries, h.value(), seen);
        }
        if (v instanceof Optional<?> o) return own(registries, o.orElse(null), seen);
        if (v instanceof Map<?, ?> m) return own(registries, m.keySet(), seen) && own(registries, m.values(), seen);
        if (v instanceof Iterable<?> all) {
            for (Object e : all) if (!own(registries, e, seen)) return false;
            return true;
        }
        if (!Dump.vanilla(v.getClass())) return true;
        for (var f : WorldgenRef.Graph.fields(v.getClass())) if (!own(registries, f.get(v), seen)) return false;
        return true;
    }

    /**
     * Whether a world is the jar's own, a pack or none: then its chunks are those that `jar` has, and are not made again. (Of the noises
     * and the carvers all are looked at: the game names some of either in its code. What cannot be told is made.)
     */
    static boolean ofTheJar(RegistryAccess registries, Generator g) {
        try {
            BiomeSource source = g.generator().getBiomeSource();
            boolean known = source instanceof TheEndBiomeSource || source instanceof MultiNoiseBiomeSource m
                && (m.stable(MultiNoiseBiomeSourceParameterLists.OVERWORLD) || m.stable(MultiNoiseBiomeSourceParameterLists.NETHER));
            if (!known || g.generator().generatorSettings().unwrapKey().isEmpty()) return false;
            for (var registry : List.of(Registries.NOISE, Registries.CARVER))
                for (var key : registries.lookupOrThrow(registry).registryKeySet())
                    if (key.identifier().getNamespace().equals("minecraft") && !own(registries, key)) return false;
            for (Holder<Biome> biome : source.possibleBiomes()) if (biome.unwrapKey().isEmpty() || !own(registries, biome.unwrapKey().get())) return false;
            return own(registries, g.generator().generatorSettings(), new IdentityHashMap<>());
        } catch (Throwable e) {
            System.err.println("worldgen_packs: " + g.name() + ": whether it is the jar's cannot be told: " + e);
            return false;
        }
    }

    /** WorldgenGolden.ChunkMaker, by any generator in a level of any height. */
    static final class Maker {
        final Generator of;
        final NoiseGeneratorSettings settings;
        final RandomState state;
        final Method doFill, doCreateBiomes, buildSurface, generateCarvers;
        final Aquifer.FluidPicker fluids;
        final PalettedContainerFactory containers;

        Maker(RegistryAccess registries, Generator of, RandomState state) throws Exception {
            this.of = of;
            this.state = state;
            settings = of.generator().generatorSettings().value();
            doFill = method(NoiseBasedChunkGenerator.class, "doFill", NoiseChunk.class, ChunkAccess.class);
            doCreateBiomes = method(ChunkGenerator.class, "doCreateBiomes", Blender.class, RandomState.class, ChunkAccess.class);
            buildSurface = method(NoiseBasedChunkGenerator.class, "buildSurface", ChunkAccess.class, NoiseChunk.class, RandomState.class, BiomeManager.class,
                Set.class, MaterialRule.class);
            generateCarvers = method(NoiseBasedChunkGenerator.class, "generateCarvers", ChunkAccess.class, Blender.class, NoiseChunk.class, RandomState.class,
                BiomeManager.class, WorldGenRegion.class, MaterialRule.class);
            fluids = (Aquifer.FluidPicker) ((Supplier<?>) WorldgenRef.field(of.generator(), "globalFluidPicker")).get();
            containers = PalettedContainerFactory.create(registries);
        }

        static Method method(Class<?> of, String name, Class<?>... parameters) throws Exception {
            Method m = of.getDeclaredMethod(name, parameters);
            m.setAccessible(true);
            return m;
        }

        /** The chunk at (cx, cz) and the eight around it, each with its biomes as the `biomes` status fills them. [dx + 1][dz + 1]. */
        ProtoChunk[][] neighbourhood(int cx, int cz) throws Throwable {
            ProtoChunk[][] chunks = new ProtoChunk[3][3];
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz) {
                    ProtoChunk chunk = new ProtoChunk(new ChunkPos(cx + dx, cz + dz), UpgradeData.EMPTY, of.level(), containers, null);
                    fresh(() -> doCreateBiomes.invoke(of.generator(), Blender.empty(), state, chunk));
                    chunk.setPersistedStatus(ChunkStatus.BIOMES);
                    chunks[dx + 1][dz + 1] = chunk;
                }
            return chunks;
        }

        static Set<Holder<Biome>> biomes(ProtoChunk[][] chunks) {
            Set<Holder<Biome>> biomes = new HashSet<>();
            for (ProtoChunk[] row : chunks)
                for (ProtoChunk chunk : row)
                    for (LevelChunkSection section : chunk.getSections()) section.getBiomes().getAll(biomes::add);
            return biomes;
        }

        NoiseChunk noiseChunk(ProtoChunk chunk) {
            NoiseSettings noise = settings.noiseSettings().clampToHeightAccessor(of.level());
            DensityVolume volume = new DensityVolume(16, noise.height(), 16, chunk.getPos().getMinBlockX(), noise.minY(), chunk.getPos().getMinBlockZ());
            return new NoiseChunk(state, Beardifier.EMPTY, settings, fluids, Blender.empty(), volume);
        }
    }

    static void chunk(WorldgenGolden.Out o, Maker maker, int cx, int cz) throws Throwable {
        ProtoChunk[][] around = maker.neighbourhood(cx, cz);
        ProtoChunk chunk = around[1][1];
        long biomes = 0xcbf29ce484222325L;
        for (int section = 0; section < chunk.getSectionsCount(); ++section)
            for (int x = 0; x < 4; ++x)
                for (int y = 0; y < 4; ++y)
                    for (int z = 0; z < 4; ++z) biomes = WorldgenGolden.fnv(biomes, chunk.getSection(section).getNoiseBiome(x, y, z).getRegisteredName().hashCode());
        o.i64(biomes);
        // (NoiseBasedChunkGenerator.buildTerrain: "if (noiseSettings.height() <= 0) return completedFuture(chunk)".)
        if (maker.settings.noiseSettings().clampToHeightAccessor(maker.of.level()).height() <= 0) {
            for (int stage = 0; stage < 3; ++stage) WorldgenGolden.stage(o, chunk, false);
            return;
        }
        MaterialRule rule = maker.settings.materialRule().value();
        NoiseBasedChunkGenerator generator = maker.of.generator();
        NoiseChunk noise = maker.noiseChunk(chunk);
        maker.doFill.invoke(generator, noise, chunk);
        WorldgenGolden.stage(o, chunk, false);
        BiomeManager manager = new BiomeManager((qx, qy, qz) -> around[(qx >> 2) - cx + 1][(qz >> 2) - cz + 1].getNoiseBiome(qx, qy, qz), BiomeManager.obfuscateSeed(SEED));
        maker.buildSurface.invoke(generator, chunk, noise, maker.state, manager, Maker.biomes(around), rule);
        WorldgenGolden.stage(o, chunk, false);
        fresh(() -> maker.generateCarvers.invoke(generator, chunk, Blender.empty(), noise, maker.state, manager, null, rule));
        WorldgenGolden.stage(o, chunk, false);
        noise.close();
    }

    static void world(WorldgenGolden.Out o, RegistryAccess registries, Generator g, long deadline) throws Throwable {
        NoiseGeneratorSettings settings = g.generator().generatorSettings().value();
        RandomState state = RandomState.create(registries.lookupOrThrow(Registries.NOISE), SEED, settings);
        Random script = new Random(g.name().hashCode() + SEED);
        ChunkPos origin = g.generator().getOrigin(state);
        o.i32(origin.x());
        o.i32(origin.z());
        Map<String, DensityFunction> roots = new LinkedHashMap<>();
        WorldgenRef.components("router", settings.noiseRouter(), roots);
        if (settings.aquifers().isPresent()) WorldgenRef.components("aquifer", settings.aquifers().get(), roots);
        o.i32(roots.size());
        for (Map.Entry<String, DensityFunction> e : roots.entrySet()) {
            o.str(e.getKey());
            DensitySampler sampler = state.getSampler(e.getValue());
            for (int n = 0; n < ROOT_POINTS; ++n) {
                int[] at = place(script, n < 2 ? 100 : 30000);
                for (int v : at) o.i32(v);
                o.i32(bits(sampler.sampleValue(SamplerContext.EMPTY_UNCACHED, at[0], at[1], at[2])));
            }
        }
        for (int n = 0; n < COLUMNS; ++n) {
            int x = script.nextInt(60000) - 30000, z = script.nextInt(60000) - 30000;
            o.i32(x);
            o.i32(z);
            o.i32(g.generator().getBaseHeight(x, z, Heightmap.Types.WORLD_SURFACE_WG, g.level(), state));
            o.i32(g.generator().getBaseHeight(x, z, Heightmap.Types.OCEAN_FLOOR_WG, g.level(), state));
        }
        Maker maker = new Maker(registries, g, state);
        o.i32(CHUNKS);
        for (int n = 0; n < CHUNKS; ++n) {
            inTime(deadline);
            int cx = n == 0 ? 0 : script.nextInt(4000) - 2000, cz = n == 0 ? 0 : script.nextInt(4000) - 2000;
            o.i32(cx);
            o.i32(cz);
            chunk(o, maker, cx, cz);
        }
    }

    // ------------------------------------------------------------------------------- main

    static final Set<String> PARTS = Set.of("worlds", "order", "structures");

    /** What is asked of a pack beside its worlds, a file of its own: it costs nothing else if it fails. */
    static void part(PrintStream stdout, String what, long deadline, Body body) {
        long t0 = System.nanoTime();
        String wrong = "made";
        try {
            apart(what, deadline, body);
        } catch (Throwable e) {
            e.printStackTrace();
            wrong = "FAILED: " + root(e);
        }
        stdout.println("worldgen_packs: " + what + ": " + wrong + ", " + (System.nanoTime() - t0) / 1_000_000 + " ms");
        stdout.flush();
    }

    static void pack(PrintStream stdout, Path out, String name, Set<String> parts, Path pack) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGPACK01");
        o.str(name);
        Path packs = Files.createTempDirectory("worldgen-pack");
        try {
            Loaded loaded;
            List<Generator> worlds;
            try {
                if (pack != null) lay(pack, packs);
                loaded = load(packs, pack != null);
                worlds = worlds(loaded);
            } catch (Throwable e) {
                e.printStackTrace();
                o.str("refused: " + root(e));
                stdout.println("worldgen_packs: " + name + ": REFUSED: " + root(e));
                o.save(out.resolve(name + ".bin"));
                return;
            }
            o.str("");
            // (Ahead of all else: the tags of the jar's blocks are bound as they are in a server without a pack.)
            if (pack == null) part(stdout, "blocks.bin", System.nanoTime() + PACK_TIME, () -> WorldgenBlocks.golden(out.resolve("blocks.bin"), null));
            if (parts.contains("order")) part(stdout, name + ".order.json", System.nanoTime() + ORDER_TIME, () -> WorldgenOrder.write(out, name, loaded.registries(), worlds));
            if (parts.contains("structures"))
                part(stdout, name + ".structures.bin", System.nanoTime() + WorldgenPackStructures.MOST_NANOS * 5 / 4, () -> WorldgenPackStructures.write(
                    out.resolve(name + ".structures.bin"), name, packs, loaded.registries(),
                    worlds.stream().map(g -> new WorldgenPackStructures.World(g.name(), g.generator(), g.level())).toList(), SEED));
            if (!parts.contains("worlds")) return;
            final long deadline = System.nanoTime() + PACK_TIME;
            // (Each made apart and put into the file when it is whole: what is left behind has nothing of the file in its hands.)
            WorldgenGolden.Out functions = new WorldgenGolden.Out();
            String wrong = "";
            try {
                apart("functions", deadline, () -> functions(functions, loaded.registries(), worlds, deadline));
            } catch (Throwable e) {
                wrong = String.valueOf(root(e));
            }
            put(o, wrong, functions);
            stdout.println("worldgen_packs: " + name + ": its functions: " + (wrong.isEmpty() ? "made" : wrong));
            o.i32(worlds.size());
            for (Generator g : worlds) {
                o.str(g.name());
                o.str(g.generator().generatorSettings().unwrapKey().map(k -> k.identifier().toString()).orElse(""));
                o.i32(g.level().getMinY());
                o.i32(g.level().getHeight());
                long t0 = System.nanoTime();
                WorldgenGolden.Out of = new WorldgenGolden.Out();
                wrong = "";
                try {
                    inTime(deadline);
                    if (pack != null && ofTheJar(loaded.registries(), g)) throw new java.util.concurrent.TimeoutException("not made: it is the jar's own");
                    apart("world " + g.name(), deadline, () -> world(of, loaded.registries(), g, deadline));
                } catch (Throwable e) {
                    if (!(e instanceof java.util.concurrent.TimeoutException)) e.printStackTrace();
                    wrong = String.valueOf(root(e));
                }
                put(o, wrong, of);
                stdout.println("worldgen_packs: " + name + ": " + g.name() + ": " + (wrong.isEmpty() ? "made" : wrong) + ", " + (System.nanoTime() - t0) / 1_000_000 + " ms");
                stdout.flush();
            }
            o.save(out.resolve(name + ".bin"));
        } finally {
            try (Stream<Path> all = Files.walk(packs)) {
                for (Path p : all.sorted(Comparator.reverseOrder()).toList()) Files.delete(p);
            } catch (Exception e) {
                System.err.println("worldgen_packs: " + name + ": its folder is left behind, " + packs + ": " + e);
            }
        }
    }

    /** What went wrong, "" for nothing, and what was made if nothing did. */
    static void put(WorldgenGolden.Out o, String wrong, WorldgenGolden.Out made) {
        o.str(wrong);
        byte[] bytes = wrong.isEmpty() ? made.bytes() : new byte[0];
        o.i32(bytes.length);
        for (byte b : bytes) o.u8(b);
    }

    public static void main(String[] args) {
        final PrintStream stdout = System.out;  // Bootstrap redirects System.out into the game log
        int failed = 1;
        try {
            SharedConstants.tryDetectVersion();
            Bootstrap.bootStrap();
            Path out = Path.of(args[0]);
            Files.createDirectories(out);
            failed = 0;
            final long began = System.nanoTime();
            for (int i = 1; i < args.length; ++i) {
                String said = args[i].substring(0, args[i].indexOf('=')), path = args[i].substring(said.length() + 1), name = said.split(":")[0];
                long t0 = System.nanoTime();
                if (t0 - began > ALL_TIME) {
                    ++failed;
                    stdout.println("worldgen_packs: " + name + ": NOT MADE: the hour is up");
                    continue;
                }
                try {
                    Set<String> parts = said.contains(":") ? Set.of(said.substring(name.length() + 1).split(",")) : Set.of("worlds", "order");
                    if (!PARTS.containsAll(parts)) throw new IllegalArgumentException("no such part: " + parts);
                    pack(stdout, out, name, parts, path.isEmpty() ? null : Path.of(path));
                    stdout.println("worldgen_packs: " + name + ": done, " + (System.nanoTime() - t0) / 1_000_000 + " ms");
                } catch (Throwable e) {  // (one that cannot be done leaves the others to be done)
                    ++failed;
                    e.printStackTrace();
                    stdout.println("worldgen_packs: " + name + ": FAILED: " + e);
                }
                stdout.flush();
            }
        } catch (Throwable e) {
            e.printStackTrace();
        } finally {
            stdout.flush();
            System.exit(failed == 0 ? 0 : 1);  // worker pools of the game are not daemon threads
        }
    }
}
