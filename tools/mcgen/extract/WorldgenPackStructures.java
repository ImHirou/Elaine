// SPDX-License-Identifier: GPL-3.0-or-later
// What the jigsaw structures of data packs come to, place by place: a part of WorldgenPacks' run (tools/mcgen/worldgen_packs.py), and the
// golden script that src/worldgen/jigsaw.cpp is held to for pools, templates and versions that no file of the jar's has.
//
// Of every jigsaw structure there is with a pack, in the three dimensions of the normal preset whose noise is a generator's: ATTEMPTS
// chunks, drawn by the structure's name, and what Structure.generate makes of each - with every biome allowed, so that it is the pieces that
// are asked about and not where a biome lies (`/place structure`; worldgen::start_anywhere). Of a start every piece: its box, its place, how it
// is turned, which element it is, its junctions.
//
// No world, no level, no chunk: a structure asks the generator for heights and the templates for their jigsaws. Templates are read out of
// the pack by vanilla's own source, which brings old ones up to date.

import java.io.IOException;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Random;
import net.minecraft.core.Holder;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.registries.Registries;
import net.minecraft.resources.ResourceKey;
import net.minecraft.server.packs.PackResources;
import net.minecraft.server.packs.PackType;
import net.minecraft.server.packs.repository.FolderRepositorySource;
import net.minecraft.server.packs.repository.PackRepository;
import net.minecraft.server.packs.repository.PackSource;
import net.minecraft.server.packs.repository.ServerPacksSource;
import net.minecraft.server.packs.resources.MultiPackResourceManager;
import net.minecraft.world.level.ChunkPos;
import net.minecraft.world.level.Level;
import net.minecraft.world.level.LevelHeightAccessor;
import net.minecraft.world.level.levelgen.NoiseBasedChunkGenerator;
import net.minecraft.world.level.levelgen.RandomState;
import net.minecraft.world.level.levelgen.densityfunction.SamplerContext;
import net.minecraft.world.level.levelgen.structure.BoundingBox;
import net.minecraft.world.level.levelgen.structure.PoolElementStructurePiece;
import net.minecraft.world.level.levelgen.structure.Structure;
import net.minecraft.world.level.levelgen.structure.StructurePiece;
import net.minecraft.world.level.levelgen.structure.StructureStart;
import net.minecraft.world.level.levelgen.structure.pools.JigsawJunction;
import net.minecraft.world.level.levelgen.structure.structures.JigsawStructure;
import net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplateManager;
import net.minecraft.world.level.validation.DirectoryValidator;

final class WorldgenPackStructures {
    static final int ATTEMPTS = 4, FAR = 3000;
    /** No longer than this for one pack: what is written then is as far as it came, and says so. */
    static final long MOST_NANOS = 240L * 1_000_000_000L;

    record World(String name, NoiseBasedChunkGenerator generator, LevelHeightAccessor level) {}

    /** The game's own data and the packs in the folder `packs`, laid over one another as WorldgenPacks.load has them. */
    static MultiPackResourceManager resources(Path packs) {
        DirectoryValidator any = new DirectoryValidator(path -> true);
        PackRepository repository = new PackRepository(new ServerPacksSource(any), new FolderRepositorySource(packs, PackType.SERVER_DATA, PackSource.WORLD, any));
        repository.reload();
        List<String> on = new ArrayList<>(List.of("vanilla"));
        for (String id : repository.getAvailableIds()) if (id.startsWith("file/")) on.add(id);
        repository.setSelected(on);
        List<PackResources> open = repository.openAllSelected();
        return new MultiPackResourceManager(PackType.SERVER_DATA, open);
    }

    static void piece(WorldgenGolden.Out o, StructurePiece piece) {
        BoundingBox box = piece.getBoundingBox();
        for (int v : new int[] {box.minX(), box.minY(), box.minZ(), box.maxX(), box.maxY(), box.maxZ()}) o.i32(v);
        PoolElementStructurePiece of = (PoolElementStructurePiece) piece;
        o.i32(of.getPosition().getX());
        o.i32(of.getPosition().getY());
        o.i32(of.getPosition().getZ());
        o.u8(of.getRotation().ordinal());
        o.i32(of.getGroundLevelDelta());
        o.str(of.getElement().toString());
        o.i32(of.getJunctions().size());
        for (JigsawJunction j : of.getJunctions()) {
            o.i32(j.getSourceX());
            o.i32(j.getSourceGroundY());
            o.i32(j.getSourceZ());
            o.i32(j.getDeltaY());
            o.u8(j.getDestProjection().ordinal());
        }
    }

    /** `<name>.structures.bin`. `packs`: the folder that WorldgenPacks.lay has put the pack into. */
    static int write(Path file, String name, Path packs, RegistryAccess registries, List<World> worlds, long seed) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGPKST01");
        o.str(name);
        o.i64(seed);
        long began = System.nanoTime();
        int starts = 0, pieces = 0;
        boolean whole = true;
        try (MultiPackResourceManager resources = resources(packs)) {
            WorldgenFeatures.resources = resources;
            StructureTemplateManager templates = WorldgenStructures.manager(registries);
            List<Holder.Reference<Structure>> all = registries.lookupOrThrow(Registries.STRUCTURE).listElements()
                .filter(h -> h.value() instanceof JigsawStructure).sorted(Comparator.comparing(h -> h.key().identifier().toString())).toList();
            List<World> three = worlds.stream().filter(w -> List.of("minecraft:overworld", "minecraft:the_nether", "minecraft:the_end").contains(w.name())).toList();
            o.i32(three.size());
            for (World w : three) {
                ResourceKey<Level> level = w.name().endsWith("overworld") ? Level.OVERWORLD : w.name().endsWith("nether") ? Level.NETHER : Level.END;
                RandomState state = RandomState.createForTesting(registries.lookupOrThrow(Registries.NOISE), seed, w.generator().generatorSettings().value());
                WorldgenGolden.Out of = new WorldgenGolden.Out();
                int count = 0;
                for (Holder.Reference<Structure> h : all) {
                    // (A structure stands in the dimension that has a biome of its own; of others there is nothing to learn that this does not say.)
                    boolean here = h.value().biomes().stream().anyMatch(w.generator().getBiomeSource().possibleBiomes()::contains);
                    if (!here || !(whole &= System.nanoTime() - began < MOST_NANOS)) continue;
                    ++count;
                    String id = h.key().identifier().toString();
                    of.str(id);
                    Random script = new Random(id.hashCode() + seed);
                    for (int n = 0; n < ATTEMPTS; ++n) {
                        int cx = script.nextInt(2 * FAR) - FAR, cz = script.nextInt(2 * FAR) - FAR;
                        of.i32(cx);
                        of.i32(cz);
                        StructureStart start;
                        try {
                            start = h.value().generate(h, level, registries, w.generator(), w.generator().getBiomeSource(),
                                state.createClimateSampler(SamplerContext.builder().enableCaches().build()), state, templates, seed, new ChunkPos(cx, cz), w.level(),
                                biome -> true);
                        } catch (Exception | StackOverflowError e) {  // (a pack may be such that vanilla ends there: that is an answer too)
                            of.i32(-2);
                            of.str(String.valueOf(e));
                            continue;
                        }
                        if (start == null) {
                            of.i32(-1);
                            continue;
                        }
                        ++starts;
                        pieces += start.getPieces().size();
                        of.i32(start.getPieces().size());
                        for (StructurePiece piece : start.getPieces()) piece(of, piece);
                    }
                }
                o.str(w.name());
                o.i32(w.level().getMinY());
                o.i32(w.level().getHeight());
                o.i32(count);
                byte[] bytes = of.bytes();
                o.i32(bytes.length);
                for (byte b : bytes) o.u8(b);
            }
        }
        o.u8(whole ? 1 : 0);
        System.err.println("worldgen_packs: " + name + ": structures: " + starts + " starts, " + pieces + " pieces" + (whole ? "" : ", not all of them: the time was up") + ", "
            + (System.nanoTime() - began) / 1_000_000 + " ms");
        return o.save(file);
    }
}
