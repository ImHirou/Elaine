// SPDX-License-Identifier: GPL-3.0-or-later
// mcgen worldgen_packs: what vanilla makes of worlds that data packs have a say in - the golden scripts that the reader of those
// packs (server/packs/read/generation.cpp), its compiler (worldgen/compile.cpp) and the generator are held to.
//
//   WorldgenPacks <out dir> <name>=<pack> ...
//
// A pack is a folder, a zip, or one JSON file that maps the paths of a pack to what stands in them (tests/unit/data
// /worldgen_pack.json); "<name>=" alone is no pack: the jar's own files. Of each, <out dir>/<name>.bin is written:
//
//   functions   every density function of the pack's own namespaces, compiled by two of its worlds: values at places, volumes of
//               several shapes, and a row of questions put to one context, whose caches answer some of them
//   worlds      every dimension of the world preset "normal" and of the pack's `dimension/`, and every noise settings that none of
//               those goes by (with the overworld's biomes, in the overworld's heights): where it begins, how high the ground is in
//               some columns, and chunks as the `terrain` status leaves them step by step
//
// It loads the game as GameData does, with the pack behind the game's own: no world, no server, no network. A pack is read as
// data and nothing of it is run. Vanilla refuses some: then the file says so, and why.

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
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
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
    static final int POINTS = 20, QUESTIONS = 24, ROOT_POINTS = 6, COLUMNS = 6, CHUNKS = 12;

    /** One world to be made: a generator in a level of these heights. */
    record Generator(String name, NoiseBasedChunkGenerator generator, LevelHeightAccessor level) {}

    record Loaded(RegistryAccess registries, RegistryAccess dimensions) {}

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

    static Loaded load(Path packs) throws Exception {
        DirectoryValidator any = new DirectoryValidator(path -> true);
        PackRepository repository = new PackRepository(new ServerPacksSource(any), new FolderRepositorySource(packs, PackType.SERVER_DATA, PackSource.WORLD, any));
        repository.reload();
        List<String> on = new ArrayList<>(List.of("vanilla"));
        for (String id : repository.getAvailableIds()) if (id.startsWith("file/")) on.add(id);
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

    static void functions(WorldgenGolden.Out o, RegistryAccess registries, List<Generator> worlds) {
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
                try {
                    function(of, state.getSampler(f.value()), script);
                } catch (RuntimeException | StackOverflowError e) {
                    wrong = String.valueOf(e);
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
        ProtoChunk[][] neighbourhood(int cx, int cz) throws Exception {
            ProtoChunk[][] chunks = new ProtoChunk[3][3];
            for (int dx = -1; dx <= 1; ++dx)
                for (int dz = -1; dz <= 1; ++dz) {
                    ProtoChunk chunk = new ProtoChunk(new ChunkPos(cx + dx, cz + dz), UpgradeData.EMPTY, of.level(), containers, null);
                    WorldgenGolden.fresh(unused -> doCreateBiomes.invoke(of.generator(), Blender.empty(), state, chunk));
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

    static void chunk(WorldgenGolden.Out o, Maker maker, int cx, int cz) throws Exception {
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
        WorldgenGolden.fresh(unused -> maker.generateCarvers.invoke(generator, chunk, Blender.empty(), noise, maker.state, manager, null, rule));
        WorldgenGolden.stage(o, chunk, false);
        noise.close();
    }

    static void world(WorldgenGolden.Out o, RegistryAccess registries, Generator g) throws Exception {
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
            int cx = n == 0 ? 0 : script.nextInt(4000) - 2000, cz = n == 0 ? 0 : script.nextInt(4000) - 2000;
            o.i32(cx);
            o.i32(cz);
            chunk(o, maker, cx, cz);
        }
    }

    // ------------------------------------------------------------------------------- main

    static int pack(Path out, String name, Path pack) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGPACK01");
        o.str(name);
        Path packs = Files.createTempDirectory("worldgen-pack");
        try {
            if (pack != null) lay(pack, packs);
            Loaded loaded;
            try {
                loaded = load(packs);
            } catch (Exception e) {
                Throwable root = e;
                while (root.getCause() != null) root = root.getCause();
                o.str("refused: " + root);
                System.err.println("worldgen_packs: " + name + ": vanilla refuses it: " + root);
                return o.save(out.resolve(name + ".bin"));
            }
            o.str("");
            List<Generator> worlds = worlds(loaded);
            functions(o, loaded.registries(), worlds);
            o.i32(worlds.size());
            for (Generator g : worlds) {
                o.str(g.name());
                o.str(g.generator().generatorSettings().unwrapKey().map(k -> k.identifier().toString()).orElse(""));
                o.i32(g.level().getMinY());
                o.i32(g.level().getHeight());
                WorldgenGolden.Out of = new WorldgenGolden.Out();
                String wrong = "";
                try {
                    world(of, loaded.registries(), g);
                } catch (Exception | StackOverflowError e) {
                    Throwable root = e;
                    while (root.getCause() != null) root = root.getCause();
                    wrong = String.valueOf(root);
                    System.err.println("worldgen_packs: " + name + ": " + g.name() + ": " + root);
                }
                o.str(wrong);
                byte[] bytes = wrong.isEmpty() ? of.bytes() : new byte[0];
                o.i32(bytes.length);
                for (byte b : bytes) o.u8(b);
            }
        } finally {
            try (Stream<Path> all = Files.walk(packs)) {
                for (Path p : all.sorted(Comparator.reverseOrder()).toList()) Files.delete(p);
            }
        }
        return o.save(out.resolve(name + ".bin"));
    }

    public static void main(String[] args) throws Exception {
        final PrintStream stdout = System.out;  // Bootstrap redirects System.out into the game log
        SharedConstants.tryDetectVersion();
        Bootstrap.bootStrap();
        Path out = Path.of(args[0]);
        Files.createDirectories(out);
        for (int i = 1; i < args.length; ++i) {
            String name = args[i].substring(0, args[i].indexOf('=')), path = args[i].substring(name.length() + 1);
            long t0 = System.nanoTime();
            try {
                int bytes = pack(out, name, path.isEmpty() ? null : Path.of(path));
                stdout.println("worldgen_packs: " + name + ": " + bytes + " bytes, " + (System.nanoTime() - t0) / 1_000_000 + " ms");
            } catch (Exception | LinkageError | StackOverflowError e) {  // (one that cannot be done leaves the others to be done)
                e.printStackTrace();
                stdout.println("worldgen_packs: " + name + ": FAILED: " + e);
            }
        }
        System.exit(0);  // worker pools of the game are not daemon threads
    }
}
