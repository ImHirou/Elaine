// SPDX-License-Identifier: GPL-3.0-or-later
// mcgen worldgen (structures): vanilla's structures, run without a server.
//
// The stand of WorldgenFeatures with the statuses before `biomes` run too: what starts in a chunk
// (ChunkGenerator.createStructures), what reaches into it (createReferences), the terrain that gives
// way to it (Beardifier.forStructuresInChunk) and the pieces a decoration places.
//
//   structure_census   some starts of every structure of the overworld, the chunks they stand in
//                decorated in the order src/world/gen_pipeline.hpp takes - and what the pieces did that
//                a generator needs a rule for: reads beyond the nine chunks, entities, draws from the
//                region's own random source, and the fields of a piece that a decoration changes (a
//                piece is one object for all the chunks it stands in: what one chunk leaves in it, the
//                next finds)

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Comparator;
import java.util.IdentityHashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import net.minecraft.SharedConstants;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Holder;
import net.minecraft.core.Registry;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.Vec3i;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.core.registries.Registries;
import net.minecraft.util.RandomSource;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.EntitySpawnReason;
import net.minecraft.world.entity.EntityType;
import net.minecraft.world.entity.Mob;
import net.minecraft.world.level.chunk.ProtoChunk;
import net.minecraft.world.level.chunk.status.ChunkStatus;
import net.minecraft.world.level.levelgen.PositionalRandomFactory;
import net.minecraft.world.level.levelgen.structure.BoundingBox;
import net.minecraft.world.level.levelgen.structure.Structure;
import net.minecraft.world.level.levelgen.structure.StructurePiece;
import net.minecraft.world.level.levelgen.structure.StructureSet;
import net.minecraft.world.level.levelgen.structure.StructureStart;

final class WorldgenStructures {
    private WorldgenStructures() {}

    // ------------------------------------------------------------------------------- the pipeline's order

    static final int[] SHIFT_X = {0, 0, 2, 2, 0}, SHIFT_Z = {0, 0, 0, 2, 2};  // GenPipeline::kShiftX / kShiftZ, by pass

    /** The pass a chunk is decorated in: the one whose areas have it in their middle. */
    static int pass(int cx, int cz) {
        for (int pass = 1; pass <= 4; ++pass) {
            int lx = (cx - SHIFT_X[pass]) & 3, lz = (cz - SHIFT_Z[pass]) & 3;
            if ((lx == 1 || lx == 2) && (lz == 1 || lz == 2)) return pass;
        }
        throw new IllegalStateException();
    }

    /** Where a chunk comes in "every area of pass 1, then every area of pass 2...": pass, area, place in the area. */
    static long order(int cx, int cz) {
        int pass = pass(cx, cz);
        int a = (cx - SHIFT_X[pass]) >> 2, b = (cz - SHIFT_Z[pass]) >> 2;
        int lx = (cx - SHIFT_X[pass]) & 3, lz = (cz - SHIFT_Z[pass]) & 3;
        return (long) pass << 60 | (long) (b + (1 << 24)) << 30 | (long) (a + (1 << 24)) << 4 | (long) ((lx - 1) + (lz - 1) * 2);
    }

    // ------------------------------------------------------------------------------- what a piece is

    static List<Field> fields(Class<?> k) {
        List<Field> all = new ArrayList<>();
        for (; k != null && k != Object.class; k = k.getSuperclass())
            for (Field f : k.getDeclaredFields())
                if (!Modifier.isStatic(f.getModifiers())) {
                    f.setAccessible(true);
                    all.add(f);
                }
        return all;
    }

    static String show(Object v, int depth) throws Exception {
        if (v == null || v instanceof String || v instanceof Number || v instanceof Boolean || v instanceof Character || v instanceof Enum<?>) return String.valueOf(v);
        if (v instanceof BoundingBox b) return "[" + b.minX() + "," + b.minY() + "," + b.minZ() + ".." + b.maxX() + "," + b.maxY() + "," + b.maxZ() + "]";
        if (v instanceof Vec3i p) return "(" + p.getX() + "," + p.getY() + "," + p.getZ() + ")";
        if (v instanceof Holder<?> h) return h.getRegisteredName();
        if (v.getClass().isArray()) {
            StringBuilder s = new StringBuilder("[");
            for (int i = 0, n = Array.getLength(v); i < n; ++i) s.append(i > 0 ? "," : "").append(show(Array.get(v, i), depth - 1));
            return s + "]";
        }
        if (v instanceof Collection<?> c) {
            if (depth <= 0 || c.size() > 256) return v.getClass().getSimpleName() + "#" + c.size();
            StringBuilder s = new StringBuilder(c.size() + "[");
            int i = 0;
            for (Object e : c) s.append(i++ > 0 ? "," : "").append(show(e, depth - 1));
            return s + "]";
        }
        if (v instanceof Map<?, ?> m) return v.getClass().getSimpleName() + "#" + m.size();
        String name = v.getClass().getName();
        if (depth > 0 && name.startsWith("net.minecraft.world.level.levelgen.structure.") && !name.contains("StructureTemplate") && !name.contains("PieceType")) {
            StringBuilder s = new StringBuilder(v.getClass().getSimpleName() + "{");
            for (Field f : fields(v.getClass())) s.append(f.getName()).append('=').append(show(f.get(v), depth - 1)).append(' ');
            return s + "}";
        }
        return v.getClass().getSimpleName();
    }

    /** Every field of a piece, by name. */
    static Map<String, String> dump(StructurePiece piece) throws Exception {
        Map<String, String> out = new LinkedHashMap<>();
        for (Field f : fields(piece.getClass())) out.put(f.getDeclaringClass().getSimpleName() + "." + f.getName(), show(f.get(piece), 2));
        return out;
    }

    // ------------------------------------------------------------------------------- the census

    /** The region's own random source (WorldGenRegion.getRandom), saying who draws from it. */
    static final class Counted implements RandomSource {
        final RandomSource of;
        final Watching watch;

        Counted(RandomSource of, Watching watch) {
            this.of = of;
            this.watch = watch;
        }

        private void drew() {
            String[] who = StackWalker.getInstance().walk(frames -> {
                String caller = null, spawn = null;
                var it = frames.iterator();
                for (int n = 0; it.hasNext() && n < 48; ++n) {
                    var frame = it.next();
                    String k = frame.getClassName();
                    if (caller == null && !k.startsWith("WorldgenStructures") && !k.equals("net.minecraft.util.RandomSource") && !k.equals("net.minecraft.util.Mth")
                        && !k.equals("net.minecraft.util.Util"))
                        caller = k.substring(k.lastIndexOf('.') + 1) + "." + frame.getMethodName();
                    if (spawn == null && frame.getMethodName().equals("finalizeSpawn")) spawn = k.substring(k.lastIndexOf('.') + 1);
                }
                return new String[] {caller, spawn};
            });
            watch.drew(who[0] + (who[1] != null ? " [in finalizeSpawn]" : ""));
        }

        @Override
        public RandomSource fork() {
            drew();
            return of.fork();
        }

        @Override
        public PositionalRandomFactory forkPositional() {
            drew();
            return of.forkPositional();
        }

        @Override
        public void setSeed(long seed) {
            of.setSeed(seed);
        }

        @Override
        public int nextInt() {
            drew();
            return of.nextInt();
        }

        @Override
        public int nextInt(int bound) {
            drew();
            return of.nextInt(bound);
        }

        @Override
        public long nextLong() {
            drew();
            return of.nextLong();
        }

        @Override
        public boolean nextBoolean() {
            drew();
            return of.nextBoolean();
        }

        @Override
        public float nextFloat() {
            drew();
            return of.nextFloat();
        }

        @Override
        public double nextDouble() {
            drew();
            return of.nextDouble();
        }

        @Override
        public double nextGaussian() {
            drew();
            return of.nextGaussian();
        }
    }

    static final class Of {  // what one structure (or feature) did
        int starts, chunks;
        final Map<String, int[]> entities = new TreeMap<>();
        final Map<String, long[]> draws = new TreeMap<>();
        /** "Class.field" -> [times changed, of them while the piece stood in more than one chunk, widest piece in blocks]. */
        final Map<String, int[]> changed = new TreeMap<>();
        final Map<String, String> example = new TreeMap<>();
        int widest;  // the widest piece, in blocks (x or z)
    }

    static final class Watching implements WorldgenFeatures.Watch {
        final WorldgenFeatures.Stand stand;
        final Registry<Structure> registry;
        final Map<String, Of> of = new TreeMap<>();
        WorldgenFeatures.Region region;
        final IdentityHashMap<StructurePiece, Map<String, String>> before = new IdentityHashMap<>();
        final IdentityHashMap<StructurePiece, String> owner = new IdentityHashMap<>();
        /** In this chunk's decoration so far: a mob was finished (its draws are an entity's business), and what drew after it. */
        boolean finished;
        final List<String> after = new ArrayList<>();
        final Map<String, long[]> afterSpawn = new TreeMap<>();

        Watching(WorldgenFeatures.Stand stand) {
            this.stand = stand;
            registry = stand.world.registries().lookupOrThrow(Registries.STRUCTURE);
        }

        Of of(String name) {
            return of.computeIfAbsent(name, unused -> new Of());
        }

        String name(Structure structure) {
            String s = registry.getKey(structure).toString();
            return "structure:" + (s.startsWith("minecraft:") ? s.substring(10) : s);
        }

        void drew(String who) {
            if (region == null) return;
            of(region.placing()).draws.computeIfAbsent(who, unused -> new long[1])[0]++;
            boolean spawn = who.endsWith("[in finalizeSpawn]");
            if (spawn) finished = true;
            else if (finished) afterSpawn.computeIfAbsent(region.placing() + " <- " + who, unused -> new long[1])[0]++;
        }

        @Override
        public void begin(WorldgenFeatures.Region made, ProtoChunk center) throws Exception {
            region = made;
            finished = false;
            Field random = net.minecraft.server.level.WorldGenRegion.class.getDeclaredField("random");
            random.setAccessible(true);
            random.set(made, new Counted((RandomSource) random.get(made), this));
            before.clear();
            owner.clear();
            for (var e : center.getAllReferences().entrySet())
                for (long key : e.getValue()) {
                    int x = (int) key, z = (int) (key >> 32);  // ChunkPos.pack
                    StructureStart start = stand.started.get(WorldgenFeatures.Stand.key(x, z)).getStartForStructure(e.getKey());
                    if (start == null) throw new IllegalStateException("a reference to no start");
                    for (StructurePiece piece : start.getPieces()) {
                        before.put(piece, dump(piece));
                        owner.put(piece, name(e.getKey()));
                    }
                }
        }

        @Override
        public void entity(WorldgenFeatures.Region made, Entity entity) {
            of(made.placing()).entities.computeIfAbsent(EntityType.getKey(entity.getType()).getPath(), unused -> new int[1])[0]++;
        }

        @Override
        public void end(WorldgenFeatures.Region made, ProtoChunk center) throws Exception {
            region = null;
            for (var e : before.entrySet()) {
                StructurePiece piece = e.getKey();
                Of o = of(owner.get(piece));
                Map<String, String> now = dump(piece);
                BoundingBox box = piece.getBoundingBox();
                int wide = Math.max(box.getXSpan(), box.getZSpan());
                boolean crosses = (box.minX() >> 4) != (box.maxX() >> 4) || (box.minZ() >> 4) != (box.maxZ() >> 4);
                o.widest = Math.max(o.widest, wide);
                for (var f : e.getValue().entrySet()) {
                    String then = f.getValue(), is = now.get(f.getKey());
                    if (then.equals(is)) continue;
                    String key = piece.getClass().getSimpleName() + ": " + f.getKey();
                    int[] c = o.changed.computeIfAbsent(key, unused -> new int[3]);
                    ++c[0];
                    if (crosses) ++c[1];
                    c[2] = Math.max(c[2], wide);
                    o.example.putIfAbsent(key, clip(then) + " -> " + clip(is));
                }
            }
        }

        static String clip(String s) {
            return s.length() > 90 ? s.substring(0, 90) + "..." : s;
        }
    }

    // ------------------------------------------------------------------------------- finding starts

    record Found(String structure, int cx, int cz, StructureStart start) {}

    /** The first `per` starts of every structure, chunk by chunk in rings around the origin. */
    static List<Found> find(WorldgenFeatures.Stand stand, Watching watch, int per, int radius) throws Exception {
        stand.starts(0, 0);
        List<Holder<StructureSet>> sets = stand.state.possibleStructureSets();
        Map<String, Integer> have = new TreeMap<>();
        List<Found> found = new ArrayList<>();
        int wanted = 0;
        for (Structure s : watch.registry) wanted += 1;
        for (int ring = 0; ring <= radius; ++ring) {
            for (int x = -ring; x <= ring; ++x)
                for (int z = -ring; z <= ring; ++z) {
                    if (Math.max(Math.abs(x), Math.abs(z)) != ring) continue;
                    boolean any = false;
                    for (Holder<StructureSet> set : sets) any |= set.value().placement().isStructureChunk(stand.state, x, z);
                    if (!any) continue;
                    for (var e : stand.starts(x, z).getAllStarts().entrySet()) {
                        if (!e.getValue().isValid()) continue;
                        String name = watch.name(e.getKey());
                        int n = have.merge(name, 1, Integer::sum);
                        if (n <= per) found.add(new Found(name, x, z, e.getValue()));
                    }
                }
            if (ring % 64 == 0 && ring > 0) System.err.println("worldgen: structure_census: ring " + ring + ": " + have.size() + " structures found, " + found.size() + " starts kept");
        }
        StringBuilder none = new StringBuilder();
        for (Structure s : watch.registry)
            if (!have.containsKey(watch.name(s))) none.append(' ').append(watch.name(s).substring(10));
        System.err.println("worldgen: structure_census: within " + radius + " chunks: " + have + "; none of:" + none);
        return found;
    }

    // ------------------------------------------------------------------------------- entities

    /**
     * Every kind of entity a structure of the overworld makes, made as a structure makes it: a template
     * swallows whatever its entity throws (StructureTemplate.createEntityIgnoreException), so what this
     * stand cannot make would only be missing. Here it says so.
     */
    static JsonArray entities(WorldgenFeatures.Stand stand) throws Exception {
        String[] kinds = {"cushion", "villager", "zombie_villager", "cat", "horse", "sheep", "iron_golem", "allay", "cow", "pig", "armor_stand", "camel",
            "witch", "evoker", "vindicator", "drowned", "elder_guardian", "chest_minecart"};
        JsonArray failed = new JsonArray();
        WorldgenFeatures.Region region = stand.regionAround(0, 0);
        stand.region = region;
        BlockPos at = new BlockPos(8, 120, 8);
        for (String kind : kinds) {
            try {
                EntityType<?> type = BuiltInRegistries.ENTITY_TYPE.getValue(net.minecraft.resources.Identifier.withDefaultNamespace(kind));
                Entity entity = type.create(region.getLevel(), EntitySpawnReason.STRUCTURE);
                if (entity == null) throw new IllegalStateException("no entity");
                entity.snapTo(at.getX() + 0.5, at.getY(), at.getZ() + 0.5, 0.0f, 0.0f);
                if (entity instanceof Mob mob) mob.finalizeSpawn(region, region.getCurrentDifficultyAt(at), EntitySpawnReason.STRUCTURE, null);
                region.addFreshEntityWithPassengers(entity);
            } catch (Throwable e) {
                String what = kind + ": " + WorldgenFeatures.describe(e);
                System.err.println("worldgen: structure_census: entity " + what);
                failed.add(what);
            }
        }
        stand.region = null;
        // (what that put into the chunk is not a part of any structure)
        stand.chunks.get(WorldgenFeatures.Stand.key(0, 0)).getEntities().clear();
        return failed;
    }

    // ------------------------------------------------------------------------------- what a server saves of it

    static void nbt(WorldgenGolden.Out o, net.minecraft.nbt.CompoundTag tag) throws Exception {
        java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
        net.minecraft.nbt.NbtIo.write(tag, new java.io.DataOutputStream(bytes));
        o.i32(bytes.size());
        for (byte b : bytes.toByteArray()) o.u8(b);
    }

    /**
     * Of every chunk that has any: what starts in it (StructureStart.createTag: the pieces as they are now), what
     * it refers to, in the order its decoration walks them, and the entities put into it.
     */
    static int saved(WorldgenFeatures.Stand stand, java.nio.file.Path file) throws Exception {
        var context = new net.minecraft.world.level.levelgen.structure.pieces.StructurePieceSerializationContext(WorldgenFeatures.resources,
            stand.world.registries(), stand.level.server.templates);
        Registry<Structure> registry = stand.world.registries().lookupOrThrow(Registries.STRUCTURE);
        List<ProtoChunk> chunks = new ArrayList<>();
        for (ProtoChunk chunk : stand.started.values()) {
            boolean any = !chunk.getEntities().isEmpty() || !chunk.getAllReferences().isEmpty();
            for (StructureStart start : chunk.getAllStarts().values()) any |= start.isValid();
            if (any) chunks.add(chunk);
        }
        chunks.sort(Comparator.<ProtoChunk>comparingInt(c -> c.getPos().x()).thenComparingInt(c -> c.getPos().z()));
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGSTRU00");
        o.i32(chunks.size());
        for (ProtoChunk chunk : chunks) {
            o.i32(chunk.getPos().x());
            o.i32(chunk.getPos().z());
            List<Map.Entry<Structure, StructureStart>> starts = new ArrayList<>();
            for (var e : chunk.getAllStarts().entrySet())
                if (e.getValue().isValid()) starts.add(e);
            starts.sort(Comparator.comparingInt(e -> registry.getId(e.getKey())));
            o.i32(starts.size());
            for (var e : starts) {
                o.str(registry.getKey(e.getKey()).toString());
                nbt(o, e.getValue().createTag(context, chunk.getPos()));
            }
            o.i32(chunk.getAllReferences().size());
            for (var e : chunk.getAllReferences().entrySet()) {
                o.str(registry.getKey(e.getKey()).toString());
                o.i32(e.getValue().size());
                for (long key : e.getValue()) o.i64(key);
            }
            o.i32(chunk.getEntities().size());
            for (net.minecraft.nbt.CompoundTag entity : chunk.getEntities()) nbt(o, entity);
        }
        return o.save(file);
    }

    // ------------------------------------------------------------------------------- the section

    static JsonObject census(RegistryAccess registries) throws Exception {
        long seed = Long.parseLong(System.getenv().getOrDefault("WORLDGEN_SEED", String.valueOf(WorldgenRef.SEED_A)));
        WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(WorldgenRef.world(registries, seed), true);
        Watching watch = new Watching(stand);
        int per = WorldgenFeatures.env("WORLDGEN_STARTS", 2), radius = WorldgenFeatures.env("WORLDGEN_RADIUS", 160),
            most = WorldgenFeatures.env("WORLDGEN_SITE_CHUNKS", 36);
        String only = System.getenv().getOrDefault("WORLDGEN_ONLY", "");

        long t0 = System.nanoTime();
        JsonArray unmade = entities(stand);
        List<Found> found = find(stand, watch, per, radius);
        long t1 = System.nanoTime();
        System.err.println("worldgen: structure_census: " + found.size() + " starts found in " + (t1 - t0) / 1_000_000 + " ms");

        stand.watch = watch;
        JsonArray failed = new JsonArray();
        JsonArray sites = new JsonArray();
        for (Found f : found) {
            if (!only.isEmpty() && !f.structure().contains(only)) continue;
            Of o = watch.of(f.structure());
            ++o.starts;
            // The chunks its pieces stand in, the nearest to where it starts first if they are too many.
            java.util.TreeSet<Long> in = new java.util.TreeSet<>();
            for (StructurePiece piece : f.start().getPieces()) {
                BoundingBox b = piece.getBoundingBox();
                for (int x = b.minX() >> 4; x <= b.maxX() >> 4; ++x)
                    for (int z = b.minZ() >> 4; z <= b.maxZ() >> 4; ++z) in.add(WorldgenFeatures.Stand.key(x, z));
            }
            List<int[]> chunks = new ArrayList<>();
            for (long key : in) chunks.add(new int[] {(int) (key >> 32), (int) key});
            chunks.sort(Comparator.comparingInt(c -> Math.max(Math.abs(c[0] - f.cx()), Math.abs(c[1] - f.cz()))));
            int all = chunks.size();
            if (chunks.size() > most) chunks = new ArrayList<>(chunks.subList(0, most));
            chunks.sort(Comparator.comparingLong(c -> order(c[0], c[1])));
            long s0 = System.nanoTime();
            int terrains = stand.terrains, done = 0;
            for (int[] c : chunks) {
                ProtoChunk at = stand.chunks.get(WorldgenFeatures.Stand.key(c[0], c[1]));
                if (at != null && at.getPersistedStatus().isOrAfter(ChunkStatus.FEATURES)) continue;
                try {
                    stand.decorate(c[0], c[1]);
                    ++done;
                } catch (Exception | LinkageError x) {
                    String what = f.structure() + " at " + f.cx() + ", " + f.cz() + ", chunk " + c[0] + ", " + c[1] + ": " + WorldgenFeatures.describe(x);
                    System.err.println("worldgen: structure_census: " + what);
                    failed.add(what);
                    stand.region = null;
                    if (failed.size() >= 12) throw new IllegalStateException("too much fails to go on");
                }
            }
            o.chunks += done;
            JsonObject site = new JsonObject();
            site.addProperty("structure", f.structure().substring(10));
            site.addProperty("x", f.cx());
            site.addProperty("z", f.cz());
            site.addProperty("pieces", f.start().getPieces().size());
            site.addProperty("chunks", all);
            site.addProperty("decorated", done);
            sites.add(site);
            System.err.println("worldgen: structure_census: " + f.structure().substring(10) + " at " + f.cx() + ", " + f.cz() + ": " + f.start().getPieces().size() + " pieces in "
                + all + " chunks, " + done + " decorated (" + (stand.terrains - terrains) + " terrains) in " + (System.nanoTime() - s0) / 1_000_000 + " ms");
        }

        JsonObject root = new JsonObject();
        root.addProperty("version", SharedConstants.getCurrentVersion().name());
        root.addProperty("seed", seed);
        root.addProperty("decorated", stand.decorated);
        root.addProperty("terrain", stand.terrains);
        root.add("entities_not_made", unmade);
        root.add("failed", failed);
        root.add("sites", sites);
        JsonObject by = new JsonObject();
        java.util.TreeSet<String> names = new java.util.TreeSet<>(watch.of.keySet());
        names.addAll(stand.census.runs.keySet());
        for (String name : names) {
            Of o = watch.of.get(name);
            long[] counts = stand.census.counts.get(name);
            boolean structure = name.startsWith("structure:");
            if (!structure && (o == null || (o.draws.isEmpty() && o.entities.isEmpty()))) continue;  // (a feature is of interest for what it shares with structures)
            JsonObject j = new JsonObject();
            if (o != null && structure) {
                j.addProperty("starts", o.starts);
                j.addProperty("chunks", o.chunks);
                j.addProperty("widest_piece", o.widest);
            }
            long[] runs = stand.census.runs.get(name);
            if (runs != null) j.addProperty("placed_in_chunks", runs[0]);
            if (counts != null)
                for (int k = 0; k < WorldgenFeatures.KINDS; ++k) {
                    if (counts[k] == 0) continue;
                    j.addProperty(WorldgenFeatures.KIND[k], counts[k]);
                    j.addProperty(WorldgenFeatures.KIND[k] + "_farthest", stand.census.farthest.get(name)[k]);
                }
            if (o != null) {
                if (!o.entities.isEmpty()) {
                    JsonObject e = new JsonObject();
                    o.entities.forEach((k, v) -> e.addProperty(k, v[0]));
                    j.add("entities", e);
                }
                if (!o.draws.isEmpty()) {
                    JsonObject d = new JsonObject();
                    o.draws.forEach((k, v) -> d.addProperty(k, v[0]));
                    j.add("region_random", d);
                }
                if (!o.changed.isEmpty()) {
                    JsonObject c = new JsonObject();
                    o.changed.forEach((k, v) -> {
                        JsonObject one = new JsonObject();
                        one.addProperty("times", v[0]);
                        one.addProperty("in_pieces_of_several_chunks", v[1]);
                        one.addProperty("widest", v[2]);
                        one.addProperty("example", o.example.get(k));
                        c.add(k, one);
                    });
                    j.add("piece_fields_changed", c);
                }
            }
            by.add(name, j);
        }
        root.add("by", by);
        JsonObject after = new JsonObject();
        watch.afterSpawn.forEach((k, v) -> after.addProperty(k, v[0]));
        root.add("region_random_after_a_mob_was_finished", after);
        System.err.println("worldgen: structure_census: " + stand.decorated + " chunks decorated (" + stand.terrains + " with terrain) in " + (System.nanoTime() - t1) / 1_000_000 + " ms");
        return root;
    }
}
