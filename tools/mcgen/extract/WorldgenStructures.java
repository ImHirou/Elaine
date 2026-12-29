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
import net.minecraft.world.level.block.state.BlockState;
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

    // ------------------------------------------------------------------------------- tables

    static String strip(String name) {
        return name.startsWith("minecraft:") ? name.substring(10) : name;
    }

    /**
     * What the game made of data/minecraft/worldgen/structure and structure_set: the structures in the order of
     * their registry (a structure's place in its decoration step is what its random source is seeded with), the
     * biomes each may start in - its tag, resolved - and the sets a world of the overworld has, in the order a
     * chunk tries them (ChunkGeneratorStructureState.possibleStructureSets). And beside it beard.bin: the kernel
     * of Beardifier, which is made with Math.pow - HotSpot's, and so taken as the floats it came to.
     */
    static JsonObject tables(RegistryAccess registries) throws Exception {
        WorldgenRef.World world = WorldgenRef.world(registries, WorldgenRef.SEED_A);
        WorldgenGolden.ChunkMaker maker = new WorldgenGolden.ChunkMaker(world);
        var sets = registries.lookupOrThrow(Registries.STRUCTURE_SET);
        net.minecraft.world.level.chunk.ChunkGeneratorStructureState state = maker.generator.createState(sets, world.state(), world.seed());
        Registry<Structure> registry = registries.lookupOrThrow(Registries.STRUCTURE);
        JsonArray structures = new JsonArray();
        for (Structure structure : registry) {
            JsonObject j = new JsonObject();
            j.addProperty("name", strip(registry.getKey(structure).toString()));
            j.addProperty("type", strip(BuiltInRegistries.STRUCTURE_TYPE.getKey(structure.type()).toString()));
            j.addProperty("step", structure.step().ordinal());
            j.addProperty("terrain_adaptation", structure.terrainAdaptation().getSerializedName());
            JsonArray biomes = new JsonArray();
            structure.biomes().forEach(biome -> biomes.add(strip(biome.getRegisteredName())));
            j.add("biomes", biomes);
            structures.add(j);
        }
        // Every set, in the order of the registry: the sets of a world are those of them one of whose structures
        // has a biome of the world, in that order (ChunkGeneratorStructureState.createForNormal) - checked here for
        // each kind of world, since the order is the one a chunk tries them in.
        List<Holder.Reference<StructureSet>> every = sets.listElements().toList();
        for (String preset : WorldgenRef.PRESETS) {
            WorldgenRef.World of = WorldgenRef.world(registries, WorldgenRef.SEED_A, preset);
            WorldgenGolden.ChunkMaker ofMaker = new WorldgenGolden.ChunkMaker(of);
            var has = ofMaker.generator.getBiomeSource().possibleBiomes();
            List<String> filtered = new ArrayList<>(), told = new ArrayList<>();
            for (var set : every)
                if (set.value().structures().stream().anyMatch(entry -> entry.structure().value().biomes().stream().anyMatch(has::contains)))
                    filtered.add(set.getRegisteredName());
            for (Holder<StructureSet> set : ofMaker.generator.createState(sets, of.state(), of.seed()).possibleStructureSets()) told.add(set.getRegisteredName());
            if (!filtered.equals(told))
                WorldgenRef.problem("the structure sets of the " + preset + " are " + told + ", which is not the registry's order of those with a biome there: " + filtered);
        }
        JsonArray possible = new JsonArray();
        for (Holder<StructureSet> set : every) {
            JsonObject j = new JsonObject();
            j.addProperty("name", strip(set.getRegisteredName()));
            JsonArray entries = new JsonArray();
            for (StructureSet.StructureSelectionEntry entry : set.value().structures()) {
                JsonObject e = new JsonObject();
                e.addProperty("structure", strip(entry.structure().getRegisteredName()));
                e.addProperty("weight", entry.weight());
                entries.add(e);
            }
            j.add("structures", entries);
            if (set.value().placement() instanceof net.minecraft.world.level.levelgen.structure.placement.ConcentricRingsStructurePlacement rings) {
                JsonArray biomes = new JsonArray();
                rings.preferredBiomes().forEach(biome -> biomes.add(strip(biome.getRegisteredName())));
                j.add("preferred_biomes", biomes);
            }
            possible.add(j);
        }
        // (Which sets a world has does not depend on its seed.)
        WorldgenRef.World other = WorldgenRef.world(registries, WorldgenRef.SEED_B);
        List<Holder<StructureSet>> again = new WorldgenGolden.ChunkMaker(other).generator.createState(sets, other.state(), other.seed()).possibleStructureSets();
        if (!again.equals(state.possibleStructureSets())) WorldgenRef.problem("the structure sets of a world depend on its seed");

        Field kernel = net.minecraft.world.level.levelgen.Beardifier.class.getDeclaredField("BEARD_KERNEL");
        kernel.setAccessible(true);
        float[] floats = (float[]) kernel.get(null);
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        for (float f : floats) o.f32(f);
        o.save(WorldgenRef.out.resolve("beard.bin"));

        JsonObject root = new JsonObject();
        root.addProperty("version", SharedConstants.getCurrentVersion().name());
        root.add("structures", structures);
        root.add("sets", possible);
        root.addProperty("beard_kernel", floats.length);
        // The types of structure piece, in the order of their registry, each by the name of the constant
        // the game's code has for it (StructurePieceType.BURIED_TREASURE_PIECE) and the id a saved piece carries.
        JsonArray pieces = new JsonArray();
        Map<Object, String> constants = new IdentityHashMap<>();
        for (Field f : net.minecraft.world.level.levelgen.structure.pieces.StructurePieceType.class.getDeclaredFields())
            if (Modifier.isStatic(f.getModifiers()) && net.minecraft.world.level.levelgen.structure.pieces.StructurePieceType.class.isAssignableFrom(f.getType()))
                constants.put(f.get(null), f.getName());
        for (var type : BuiltInRegistries.STRUCTURE_PIECE) {
            JsonObject j = new JsonObject();
            j.addProperty("constant", constants.get(type));
            j.addProperty("id", BuiltInRegistries.STRUCTURE_PIECE.getKey(type).toString());
            pieces.add(j);
        }
        root.add("piece_types", pieces);
        // The loot tables the game's code names (BuiltInLootTables): a chest a piece sets names one of these.
        JsonObject loot = new JsonObject();
        for (Field f : net.minecraft.world.level.storage.loot.BuiltInLootTables.class.getDeclaredFields())
            if (Modifier.isStatic(f.getModifiers()) && f.getType() == net.minecraft.resources.ResourceKey.class) {
                f.setAccessible(true);
                loot.addProperty(f.getName(), ((net.minecraft.resources.ResourceKey<?>) f.get(null)).identifier().toString());
            }
        root.add("loot_tables", loot);
        // What the classes of the structures that are made of templates keep in their own fields: which templates,
        // their pivots and offsets, which loot a marker names.
        JsonObject held = new JsonObject();
        for (Class<?> k : new Class<?>[] {net.minecraft.world.level.levelgen.structure.structures.IglooPieces.class,
                                          net.minecraft.world.level.levelgen.structure.structures.ShipwreckPieces.class,
                                          net.minecraft.world.level.levelgen.structure.structures.OceanRuinPieces.class,
                                          net.minecraft.world.level.levelgen.structure.structures.RuinedPortalStructure.class,
                                          net.minecraft.world.level.levelgen.structure.structures.NetherFossilPieces.class})
            held.add(k.getSimpleName(), statics(k));
        root.add("pieces", held);
        root.addProperty("templates", templates(registries));
        root.addProperty("pools", pools(registries));
        return root;
    }

    static com.google.gson.JsonElement plain(Object v) {
        if (v instanceof net.minecraft.resources.Identifier || v instanceof String) return new com.google.gson.JsonPrimitive(v.toString());
        if (v instanceof Number n) return new com.google.gson.JsonPrimitive(n);
        if (v instanceof net.minecraft.resources.ResourceKey<?> key) return new com.google.gson.JsonPrimitive(key.identifier().toString());
        if (v instanceof BlockPos pos) {
            JsonArray a = new JsonArray();
            a.add(pos.getX());
            a.add(pos.getY());
            a.add(pos.getZ());
            return a;
        }
        if (v instanceof Object[] array) {
            JsonArray a = new JsonArray();
            for (Object e : array) a.add(plain(e));
            return a;
        }
        if (v instanceof Map<?, ?> map) {
            JsonObject o = new JsonObject();
            for (var e : new TreeMap<>(map.entrySet().stream().collect(java.util.stream.Collectors.toMap(x -> x.getKey().toString(), x -> x.getValue()))).entrySet())
                o.add(e.getKey(), plain(e.getValue()));
            return o;
        }
        return null;
    }

    /** The static fields of a class that are names, places, numbers, or arrays and maps of those. */
    static JsonObject statics(Class<?> k) throws Exception {
        JsonObject o = new JsonObject();
        for (Field f : k.getDeclaredFields()) {
            if (!Modifier.isStatic(f.getModifiers())) continue;
            f.setAccessible(true);
            com.google.gson.JsonElement value = plain(f.get(null));
            if (value != null) o.add(f.getName(), value);
        }
        return o;
    }

    // ------------------------------------------------------------------------------- templates

    static final long SEED_HERE = 0x5EED5EED5EED5EEDL;

    /** A compound's entries as they are written: what lies between the beginning of a compound and its end. */
    static byte[] entries(net.minecraft.nbt.CompoundTag tag) throws Exception {
        java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
        net.minecraft.nbt.NbtIo.write(tag, new java.io.DataOutputStream(bytes));
        byte[] all = bytes.toByteArray();  // (a compound, a name of no letters, the entries, an end)
        return java.util.Arrays.copyOfRange(all, 3, all.length - 1);
    }

    static void blob(WorldgenGolden.Out o, byte[] bytes) {
        o.i32(bytes.length);
        for (byte b : bytes) o.u8(b);
    }

    /**
     * templates.bin: every structure template of the game, as the game holds it once it is loaded
     * (StructureTemplate): its size; each palette's blocks in the order they are kept - where, which
     * state, and which of the template's tags; the entities.
     *
     * A tag is what a block of a template carries besides its state, and is one of:
     *   0  a block entity's: the block entity's type, whether it draws a seed for its loot
     *      (RandomizableContainer) and keeps it (the tag names a loot table), and what the block entity
     *      saves once it has read the tag - the entries of BlockEntity.saveWithFullMetadata but for id,
     *      x, y, z and LootTableSeed, as they are written
     *   1  a structure block's that marks a place (StructureMode.DATA): the word it carries
     *   2  a jigsaw's: name, target, pool, joint, the state it becomes (-1: its tag names none), its two priorities
     *   3  any other: a block entity's tag that no block entity reads (a structure block of another mode,
     *      a block without a block entity)
     * An entity is where it stands (Vec3) and the block it is at, how it is turned, whether its tag
     * names the block it hangs at (block_pos), whether it was saved with the bonus a mob is given as it spawns
     * (the attribute modifier random_spawn_bonus of follow_range), and its tag but for Pos, UUID, Rotation and block_pos.
     */
    @SuppressWarnings("unchecked")
    static int templates(RegistryAccess registries) throws Exception {
        var manager = manager(registries);
        java.util.TreeSet<String> ids = templateIds();
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGTMPL03");
        o.i32(ids.size());
        var blocks = registries.lookupOrThrow(Registries.BLOCK);
        int tagCount = 0, blockCount = 0, entityCount = 0;
        for (String id : ids) {
            var template = manager.get(net.minecraft.resources.Identifier.parse(id)).orElseThrow();
            o.str(id);
            o.i32(template.getSize().getX());
            o.i32(template.getSize().getY());
            o.i32(template.getSize().getZ());
            List<Object> palettes = (List<Object>) WorldgenFeatures.field(template.getClass(), "palettes").get(template);
            Map<String, Integer> tagOf = new java.util.LinkedHashMap<>();
            WorldgenGolden.Out tags = new WorldgenGolden.Out(), body = new WorldgenGolden.Out();
            body.i32(palettes.size());
            for (Object palette : palettes) {
                var infos = ((net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplate.Palette) palette).blocks();
                body.i32(infos.size());
                for (var info : infos) {
                    for (int v : new int[] {info.pos().getX(), info.pos().getY(), info.pos().getZ()}) {
                        if (v < 0 || v > 255) throw new IllegalStateException(id + " has a block at " + info.pos());
                        body.u8(v);
                    }
                    body.i32(net.minecraft.world.level.block.Block.getId(info.state()));
                    int tag = 0;
                    if (info.nbt() != null) {
                        String key = BuiltInRegistries.BLOCK.getKey(info.state().getBlock()) + " " + info.nbt();
                        Integer have = tagOf.get(key);
                        if (have == null) {
                            have = tagOf.size() + 1;
                            tagOf.put(key, have);
                            tag(tags, id, info.state(), info.nbt(), registries, blocks);
                        }
                        tag = have;
                    }
                    body.i32(tag);
                    ++blockCount;
                }
            }
            o.i32(tagOf.size());
            for (byte b : tags.bytes()) o.u8(b);
            for (byte b : body.bytes()) o.u8(b);
            tagCount += tagOf.size();
            List<Object> entities = (List<Object>) WorldgenFeatures.field(template.getClass(), "entityInfoList").get(template);
            o.i32(entities.size());
            for (Object e : entities) {
                var info = (net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplate.StructureEntityInfo) e;
                o.f64(info.pos.x);
                o.f64(info.pos.y);
                o.f64(info.pos.z);
                o.i32(info.blockPos.getX());
                o.i32(info.blockPos.getY());
                o.i32(info.blockPos.getZ());
                net.minecraft.nbt.CompoundTag nbt = info.nbt.copy();
                var rotation = nbt.getListOrEmpty("Rotation");
                o.f32(rotation.getFloatOr(0, 0.0f));
                o.f32(rotation.getFloatOr(1, 0.0f));
                o.u8(nbt.contains("block_pos") ? 1 : 0);
                // (Mob.finalizeSpawn gives a mob that has none a bonus to how far it follows - and draws for it. A mob
                // that was saved with one keeps it.)
                boolean bonus = false;
                for (net.minecraft.nbt.Tag attribute : nbt.getListOrEmpty("attributes"))
                    if (attribute instanceof net.minecraft.nbt.CompoundTag a && a.getStringOr("id", "").equals("minecraft:follow_range"))
                        for (net.minecraft.nbt.Tag modifier : a.getListOrEmpty("modifiers"))
                            bonus |= modifier instanceof net.minecraft.nbt.CompoundTag m && m.getStringOr("id", "").equals("minecraft:random_spawn_bonus");
                o.u8(bonus ? 1 : 0);
                for (String key : new String[] {"Pos", "UUID", "Rotation", "block_pos"}) nbt.remove(key);
                o.str(nbt.getStringOr("id", ""));
                blob(o, entries(nbt));
                ++entityCount;
            }
        }
        o.save(WorldgenRef.out.resolve("templates.bin"));
        System.err.println("worldgen: templates: " + ids.size() + " templates, " + blockCount + " blocks, " + tagCount + " tags, " + entityCount + " entities");
        return ids.size();
    }

    /**
     * pools.bin: of every template pool of the game, in the order of their names, each of its elements as a
     * piece of a jigsaw structure saves it (PoolElementStructurePiece: "pool_element", StructurePoolElement.CODEC) -
     * the entries of the compound, as they are written. What a pool is otherwise, its file says.
     */
    static int pools(RegistryAccess registries) throws Exception {
        var pools = registries.lookupOrThrow(Registries.TEMPLATE_POOL);
        var ops = registries.createSerializationContext(net.minecraft.nbt.NbtOps.INSTANCE);
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGPOOL01");
        java.util.TreeMap<String, net.minecraft.world.level.levelgen.structure.pools.StructureTemplatePool> byName = new java.util.TreeMap<>();
        pools.listElements().forEach(holder -> byName.put(holder.key().identifier().toString(), holder.value()));
        o.i32(byName.size());
        for (var e : byName.entrySet()) {
            o.str(e.getKey());
            @SuppressWarnings("unchecked")
            List<com.mojang.datafixers.util.Pair<net.minecraft.world.level.levelgen.structure.pools.StructurePoolElement, Integer>> raw =
                (List<com.mojang.datafixers.util.Pair<net.minecraft.world.level.levelgen.structure.pools.StructurePoolElement, Integer>>)
                    WorldgenFeatures.field(e.getValue().getClass(), "rawTemplates").get(e.getValue());
            o.i32(raw.size());
            for (var pair : raw) {
                o.i32(pair.getSecond());
                var saved = net.minecraft.world.level.levelgen.structure.pools.StructurePoolElement.CODEC.encodeStart(ops, pair.getFirst()).getOrThrow();
                blob(o, entries((net.minecraft.nbt.CompoundTag) saved));
            }
        }
        o.save(WorldgenRef.out.resolve("pools.bin"));
        return byName.size();
    }

    /** Every block that stands in a structure template of the game, or that a jigsaw of one becomes. */
    @SuppressWarnings("unchecked")
    static java.util.Set<net.minecraft.world.level.block.Block> templateBlocks(RegistryAccess registries) throws Exception {
        var manager = manager(registries);
        var blocks = registries.lookupOrThrow(Registries.BLOCK);
        java.util.Set<net.minecraft.world.level.block.Block> found = java.util.Collections.newSetFromMap(new IdentityHashMap<>());
        for (String id : templateIds()) {
            var template = manager.get(net.minecraft.resources.Identifier.parse(id)).orElseThrow();
            for (Object palette : (List<Object>) WorldgenFeatures.field(template.getClass(), "palettes").get(template))
                for (var info : ((net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplate.Palette) palette).blocks()) {
                    found.add(info.state().getBlock());
                    if (info.nbt() != null && info.state().is(net.minecraft.world.level.block.Blocks.JIGSAW))
                        try {
                            found.add(net.minecraft.commands.arguments.blocks.BlockStateParser.parseForBlock(blocks, info.nbt().getStringOr("final_state", "minecraft:air"), true)
                                .blockState().getBlock());
                        } catch (com.mojang.brigadier.exceptions.CommandSyntaxException e) {
                            // (vanilla makes it air)
                        }
                }
        }
        return found;
    }

    /** A StructureTemplateManager that reads the game's own templates. */
    static net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplateManager manager(RegistryAccess registries) throws Exception {
        var manager = WorldgenFeatures.blank(net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplateManager.class);
        Field lister = manager.getClass().getDeclaredField("RESOURCE_STRUCTURE_LISTER");
        lister.setAccessible(true);
        WorldgenFeatures.set(manager, "structureRepository", new java.util.concurrent.ConcurrentHashMap<>());
        WorldgenFeatures.set(manager, "sources", List.of(new net.minecraft.world.level.levelgen.structure.templatesystem.loader.ResourceManagerTemplateSource(
            net.minecraft.util.datafix.DataFixers.getDataFixer(), registries.lookupOrThrow(Registries.BLOCK), WorldgenFeatures.resources,
            (net.minecraft.resources.FileToIdConverter) lister.get(null))));
        return manager;
    }

    /** The names of every structure template the game has. */
    static java.util.TreeSet<String> templateIds() {
        java.util.TreeSet<String> ids = new java.util.TreeSet<>();
        for (var id : WorldgenFeatures.resources.listResources("structure", id -> id.getPath().endsWith(".nbt")).keySet()) {
            String path = id.getPath();
            ids.add(id.getNamespace() + ":" + path.substring("structure/".length(), path.length() - ".nbt".length()));
        }
        return ids;
    }

    static void tag(WorldgenGolden.Out o, String template, BlockState state, net.minecraft.nbt.CompoundTag nbt, RegistryAccess registries,
                    net.minecraft.core.HolderLookup<net.minecraft.world.level.block.Block> blocks) throws Exception {
        if (state.is(net.minecraft.world.level.block.Blocks.STRUCTURE_BLOCK)) {
            var mode = nbt.read("mode", net.minecraft.world.level.block.state.properties.StructureMode.LEGACY_CODEC).orElse(null);
            if (mode == net.minecraft.world.level.block.state.properties.StructureMode.DATA) {
                o.u8(1);
                o.str(nbt.getStringOr("metadata", ""));
            } else {
                o.u8(3);
            }
            return;
        }
        if (state.is(net.minecraft.world.level.block.Blocks.JIGSAW)) {
            // (As the game reads it: StructureTemplate.JigsawBlockInfo.parse - with what is not said, said.)
            var info = net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplate.JigsawBlockInfo.parse(
                new net.minecraft.world.level.levelgen.structure.templatesystem.StructureTemplate.StructureBlockInfo(BlockPos.ZERO, state, nbt));
            o.u8(2);
            o.str(info.name().toString());
            o.str(info.target().toString());
            o.str(info.pool().identifier().toString());
            o.str(info.jointType().getSerializedName());
            String becomes = nbt.getStringOr("final_state", "minecraft:air");
            int target = -1;  // (no state: a piece of a jigsaw structure leaves the block out, a template piece makes it air)
            try {
                target = net.minecraft.world.level.block.Block.getId(net.minecraft.commands.arguments.blocks.BlockStateParser.parseForBlock(blocks, becomes, true).blockState());
            } catch (com.mojang.brigadier.exceptions.CommandSyntaxException e) {
                System.err.println("worldgen: templates: " + template + " has a jigsaw that becomes " + becomes + ", which is no state");
            }
            o.i32(target);
            o.i32(info.placementPriority());
            o.i32(info.selectionPriority());
            return;
        }
        if (!(state.getBlock() instanceof net.minecraft.world.level.block.EntityBlock maker)) {
            o.u8(3);
            return;
        }
        net.minecraft.world.level.block.entity.BlockEntity entity = maker.newBlockEntity(BlockPos.ZERO, state);
        if (entity == null) {
            o.u8(3);
            return;
        }
        net.minecraft.nbt.CompoundTag read = nbt.copy();
        boolean draws = entity instanceof net.minecraft.world.RandomizableContainer;
        if (draws) read.putLong("LootTableSeed", SEED_HERE);
        entity.loadWithComponents(net.minecraft.world.level.storage.TagValueInput.create(net.minecraft.util.ProblemReporter.DISCARDING, registries, read));
        net.minecraft.nbt.CompoundTag saved = entity.saveWithFullMetadata(registries);
        boolean keeps = saved.contains("LootTableSeed");
        if (keeps && saved.getLongOr("LootTableSeed", 0L) != SEED_HERE) throw new IllegalStateException(template + ": a block entity with a seed of its own");
        for (String key : new String[] {"id", "x", "y", "z", "LootTableSeed"}) saved.remove(key);
        o.u8(0);
        o.str(BuiltInRegistries.BLOCK_ENTITY_TYPE.getKey(entity.getType()).toString());
        o.u8(draws ? 1 : 0);
        o.u8(keeps ? 1 : 0);
        blob(o, entries(saved));
    }

    // ------------------------------------------------------------------------------- golden

    static long fnv(long h, long v) {
        for (int i = 0; i < 8; ++i) h = (h ^ ((v >>> (8 * i)) & 0xFF)) * 0x100000001b3L;
        return h;
    }

    /**
     * structures.bin: where structures start and what a start asks of a world, as the jar's classes answer.
     *   - which chunks of a region are a set's (StructurePlacement.isStructureChunk), for three seeds, near the
     *     origin and far from it; where the strongholds are (ChunkGeneratorStructureState.getRingPositionsFor)
     *   - columns of terrain asked without a chunk (ChunkGenerator.getFirstFreeHeight, getBaseColumn)
     *   - the biome questions of a start, in sequences that share a climate sampler as a chunk's starts do
     *     (Structure.GenerationContext: the biome at a point, couldStructureExistInColumn)
     *   - the order a LongOpenHashSet of chunks is walked in (a chunk's references to one structure)
     *   - Beardifier: the density it adds at points and over volumes, for pieces and junctions drawn at random
     */
    static int golden(java.nio.file.Path file, WorldgenRef.World world) throws Exception {
        RegistryAccess registries = world.registries();
        java.util.Random script = new java.util.Random(0x57A27);
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGSTRU03");
        Registry<Structure> registry = registries.lookupOrThrow(Registries.STRUCTURE);
        var setRegistry = registries.lookupOrThrow(Registries.STRUCTURE_SET);
        var noise = world.settings().noiseSettings();
        var height = net.minecraft.world.level.LevelHeightAccessor.create(noise.minY(), noise.height());

        // ---- placements and rings
        long[] seeds = {world.seed(), WorldgenRef.SEED_B, 7L};
        int[][] regions = {{-64, -64, 128}, {100000, -50000, 64}, {-1874000, 1873000, 48}};
        o.i32(seeds.length);
        int placed = 0;
        for (long seed : seeds) {
            WorldgenRef.World w = seed == world.seed() ? world : WorldgenRef.world(registries, seed);
            WorldgenGolden.ChunkMaker maker = new WorldgenGolden.ChunkMaker(w);
            var state = maker.generator.createState(setRegistry, w.state(), seed);
            state.ensureStructuresGenerated();
            o.i64(seed);
            List<Holder<StructureSet>> sets = state.possibleStructureSets();
            o.i32(sets.size());
            for (Holder<StructureSet> set : sets) o.str(strip(set.getRegisteredName()));
            o.i32(regions.length);
            for (int[] region : regions) {
                for (int v : region) o.i32(v);
                for (Holder<StructureSet> set : sets) {
                    List<int[]> at = new ArrayList<>();
                    for (int x = 0; x < region[2]; ++x)
                        for (int z = 0; z < region[2]; ++z)
                            if (set.value().placement().isStructureChunk(state, region[0] + x, region[1] + z)) at.add(new int[] {x, z});
                    o.i32(at.size());
                    for (int[] p : at) {
                        o.u8(p[0]);
                        o.u8(p[1]);
                    }
                    placed += at.size();
                }
            }
            for (Holder<StructureSet> set : sets)
                if (set.value().placement() instanceof net.minecraft.world.level.levelgen.structure.placement.ConcentricRingsStructurePlacement rings) {
                    List<net.minecraft.world.level.ChunkPos> positions = state.getRingPositionsFor(rings);
                    o.i32(positions.size());
                    for (net.minecraft.world.level.ChunkPos pos : positions) {
                        o.i32(pos.x());
                        o.i32(pos.z());
                    }
                }
        }

        // ---- columns
        WorldgenGolden.ChunkMaker maker = new WorldgenGolden.ChunkMaker(world);
        List<int[]> columns = new ArrayList<>();
        for (int[] patch : new int[][] {{0, 0}, {60 * 16, -45 * 16}})
            for (int x = 0; x < 16; ++x)
                for (int z = 0; z < 16; ++z) columns.add(new int[] {patch[0] + x, patch[1] + z});
        for (int i = 0; i < 240; ++i) columns.add(new int[] {script.nextInt(40000) - 20000, script.nextInt(40000) - 20000});
        o.i32(columns.size());
        int whole = 0;
        for (int n = 0; n < columns.size(); ++n) {
            int x = columns.get(n)[0], z = columns.get(n)[1];
            o.i32(x);
            o.i32(z);
            o.i32(maker.generator.getFirstFreeHeight(x, z, net.minecraft.world.level.levelgen.Heightmap.Types.WORLD_SURFACE_WG, height, world.state()));
            o.i32(maker.generator.getFirstFreeHeight(x, z, net.minecraft.world.level.levelgen.Heightmap.Types.OCEAN_FLOOR_WG, height, world.state()));
            net.minecraft.world.level.levelgen.NoiseColumn column = maker.generator.getBaseColumn(x, z, height, world.state());
            long hash = 0xcbf29ce484222325L;
            List<int[]> runs = new ArrayList<>();
            for (int y = noise.minY(); y < noise.minY() + noise.height(); ++y) {
                // (a solid block has no state yet, for its material is the surface's to say: it is written as stone)
                int id = net.minecraft.world.level.block.Block.getId(column.isSolid(y) ? net.minecraft.world.level.block.Blocks.STONE.defaultBlockState() : column.getBlock(y));
                hash = WorldgenGolden.fnv(hash, id);
                if (!runs.isEmpty() && runs.getLast()[1] == id) runs.getLast()[0]++;
                else runs.add(new int[] {1, id});
            }
            o.i64(hash);
            boolean all = n % 8 == 0;
            o.u8(all ? 1 : 0);
            if (all) {
                ++whole;
                o.i32(runs.size());
                for (int[] run : runs) {
                    o.i32(run[0]);
                    o.i32(run[1]);
                }
            }
        }

        // ---- the biome questions of a start
        List<String> biomeNames = new ArrayList<>();
        List<Structure> all = new ArrayList<>();
        for (Structure structure : registry) all.add(structure);
        final int scripts = 160, questions = 8;
        WorldgenGolden.Out q = new WorldgenGolden.Out();
        int[] yes = new int[1];
        for (int n = 0; n < scripts; ++n) {
            int cx = script.nextInt(4000) - 2000, cz = script.nextInt(4000) - 2000;
            q.i32(cx);
            q.i32(cz);
            WorldgenGolden.fresh(unused -> {
                // (ChunkGenerator.createStructures: one sampler for everything that may start in the chunk)
                var sampler = world.state().createClimateSampler(net.minecraft.world.level.levelgen.densityfunction.SamplerContext.builder().enableCaches().build());
                for (int k = 0; k < questions; ++k) {
                    Structure structure = all.get(script.nextInt(all.size()));
                    var context = new Structure.GenerationContext(registries, maker.generator, maker.biomeSource, sampler, world.state(), null, world.seed(),
                        new net.minecraft.world.level.ChunkPos(cx, cz), height, structure.biomes()::contains);
                    int x = cx * 16 + script.nextInt(48) - 16, z = cz * 16 + script.nextInt(48) - 16;
                    if (script.nextBoolean()) {
                        int y = script.nextInt(4) == 0 ? script.nextInt(noise.height()) + noise.minY() : 40 + script.nextInt(80);
                        String name = context.noiseBiomeResolver().getNoiseBiome(x >> 2, y >> 2, z >> 2).getRegisteredName();
                        if (!biomeNames.contains(name)) biomeNames.add(name);
                        q.u8(0);
                        q.i32(x);
                        q.i32(y);
                        q.i32(z);
                        q.u8(biomeNames.indexOf(name));
                    } else {
                        boolean whole_ = script.nextInt(3) != 0;
                        int y0 = whole_ ? noise.minY() - 1 : script.nextInt(200) - 64, y1 = whole_ ? noise.minY() + noise.height() - 1 : y0 + script.nextInt(120);
                        boolean could = context.couldStructureExistInColumn(x, z, y0, y1);
                        yes[0] += could ? 1 : 0;
                        q.u8(1);
                        q.i32(x);
                        q.i32(z);
                        q.i32(y0);
                        q.i32(y1);
                        q.i32(registry.getId(structure));
                        q.u8(could ? 1 : 0);
                    }
                }
            });
        }
        o.i32(biomeNames.size());
        for (String name : biomeNames) o.str(name);
        o.i32(scripts);
        o.i32(questions);
        for (byte b : q.bytes()) o.u8(b);

        // ---- the order of a set of chunks
        final int orders = 80;
        o.i32(orders);
        for (int n = 0; n < orders; ++n) {
            it.unimi.dsi.fastutil.longs.LongOpenHashSet set = new it.unimi.dsi.fastutil.longs.LongOpenHashSet();
            int count = 1 + script.nextInt(n < 60 ? 12 : 60), cx = n % 3 == 0 ? 0 : script.nextInt(2000) - 1000, cz = n % 3 == 0 ? 0 : script.nextInt(2000) - 1000;
            List<Long> added = new ArrayList<>();
            // (as createReferences adds them: the chunks around, x by x)
            for (int dx = -8; dx <= 8 && added.size() < count; ++dx)
                for (int dz = -8; dz <= 8 && added.size() < count; ++dz)
                    if (script.nextInt(289) < count * 2 && set.add(net.minecraft.world.level.ChunkPos.pack(cx + dx, cz + dz)))
                        added.add(net.minecraft.world.level.ChunkPos.pack(cx + dx, cz + dz));
            o.i32(added.size());
            for (long key : added) o.i64(key);
            for (long key : set) o.i64(key);
        }

        // ---- Beardifier
        Field kernel = net.minecraft.world.level.levelgen.Beardifier.class.getDeclaredField("BEARD_KERNEL");
        kernel.setAccessible(true);
        long kernelHash = 0xcbf29ce484222325L;
        for (float f : (float[]) kernel.get(null)) kernelHash = WorldgenGolden.fnv(kernelHash, Float.floatToRawIntBits(f));
        o.i64(kernelHash);
        final int beards = 60;
        o.i32(beards);
        var adjustments = net.minecraft.world.level.levelgen.structure.TerrainAdjustment.values();
        for (int n = 0; n < beards; ++n) {
            int ox = script.nextInt(2000) - 1000, oz = script.nextInt(2000) - 1000, oy = script.nextInt(120) - 20;
            List<net.minecraft.world.level.levelgen.Beardifier.Rigid> rigids = new ArrayList<>();
            List<net.minecraft.world.level.levelgen.structure.pools.JigsawJunction> junctions = new ArrayList<>();
            BoundingBox any = null;
            int pieces = script.nextInt(5), joints = script.nextInt(4);
            if (pieces + joints == 0) pieces = 1;
            o.i32(pieces);
            for (int i = 0; i < pieces; ++i) {
                int x = ox + script.nextInt(40) - 20, y = oy + script.nextInt(16) - 8, z = oz + script.nextInt(40) - 20;
                BoundingBox box = new BoundingBox(x, y, z, x + script.nextInt(20), y + script.nextInt(14), z + script.nextInt(20));
                // (a piece of a structure without one is never among them: forStructuresInChunk takes the others only)
                var adjustment = adjustments[1 + script.nextInt(adjustments.length - 1)];
                int delta = script.nextInt(3) == 0 ? 0 : script.nextInt(5) - 1;
                rigids.add(new net.minecraft.world.level.levelgen.Beardifier.Rigid(box, adjustment, delta));
                for (int v : new int[] {box.minX(), box.minY(), box.minZ(), box.maxX(), box.maxY(), box.maxZ()}) o.i32(v);
                o.u8(adjustment.ordinal());
                o.i32(delta);
                any = any == null ? box : BoundingBox.encapsulating(any, box);
            }
            o.i32(joints);
            for (int i = 0; i < joints; ++i) {
                int x = ox + script.nextInt(40) - 20, y = oy + script.nextInt(16) - 8, z = oz + script.nextInt(40) - 20;
                junctions.add(new net.minecraft.world.level.levelgen.structure.pools.JigsawJunction(x, y, z, 0,
                    net.minecraft.world.level.levelgen.structure.pools.StructureTemplatePool.Projection.RIGID));
                o.i32(x);
                o.i32(y);
                o.i32(z);
                BoundingBox point = new BoundingBox(new BlockPos(x, y, z));
                any = any == null ? point : BoundingBox.encapsulating(any, point);
            }
            var beard = new net.minecraft.world.level.levelgen.Beardifier(List.copyOf(rigids), List.copyOf(junctions), any.inflatedBy(24));
            final int points = 48;
            o.i32(points);
            for (int i = 0; i < points; ++i) {
                // (most of them near enough to be bent, some beyond the box it reaches)
                int spread = i % 6 == 0 ? 90 : 30;
                int x = ox + script.nextInt(spread * 2) - spread, y = oy + script.nextInt(spread) - spread / 2, z = oz + script.nextInt(spread * 2) - spread;
                o.i32(x);
                o.i32(y);
                o.i32(z);
                o.f32(beard.sampleValue(null, x, y, z));
            }
            // A chunk's volume as NoiseChunk asks for it, and one of cells a few blocks apart.
            int[][] volumes = {{16, noise.height(), 16, (ox >> 4) * 16, noise.minY(), (oz >> 4) * 16, 1, 1, 1},
                {5, 9, 5, ox - 9 + script.nextInt(5), oy - 30 + script.nextInt(9), oz - 9 + script.nextInt(5), 4, 8, 4}};
            for (int[] v : volumes) {
                var volume = new net.minecraft.world.level.levelgen.densityfunction.DensityVolume(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
                var buffer = net.minecraft.world.level.levelgen.densityfunction.DensityBuffer.createUnpooled(volume.size());
                // (whatever was in the buffer is gone: the terrain's own density is added to this one afterwards)
                buffer.fill(Float.NaN);
                beard.sampleVolume(null, buffer, volume);
                for (int c : v) o.i32(c);
                long hash = 0xcbf29ce484222325L;
                int bent = 0;
                for (int i = 0; i < volume.size(); ++i) {
                    hash = WorldgenGolden.fnv(hash, Float.floatToRawIntBits(buffer.get(i)));
                    bent += buffer.get(i) != 0.0f ? 1 : 0;
                }
                o.i64(hash);
                o.i32(bent);
            }
        }
        System.err.println("worldgen: golden structures: " + placed + " chunks where a structure may start, " + columns.size() + " columns (" + whole
            + " whole), " + scripts * questions + " questions about biomes (" + biomeNames.size() + " biomes; " + yes[0] + " columns that could), " + orders
            + " sets of chunks, " + beards + " beards");
        sites(o, registries, "overworld");
        return o.save(file);
    }

    /** structures_nether.bin, structures_end.bin: the sites of the structures of another dimension (sites()). */
    static int goldenOf(java.nio.file.Path file, WorldgenRef.World overworld, String preset) throws Exception {
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGDSTR01");
        o.str(preset);
        sites(o, overworld.registries(), preset);
        return o.save(file);
    }

    /** The structures src/worldgen makes (ported_structures.txt, which `mcgen.py generate` writes), and the sets that are made of them. */
    static java.util.Set<String> portedSets(RegistryAccess registries, List<String> ported) throws Exception {
        java.util.Set<String> sets = new java.util.TreeSet<>();
        registries.lookupOrThrow(Registries.STRUCTURE_SET).listElements().forEach(set -> {
            boolean all = true;
            for (var entry : set.value().structures()) all &= ported.contains(strip(entry.structure().getRegisteredName()));
            if (all) sets.add(set.getRegisteredName());
        });
        return sets;
    }

    /**
     * The structures that are ported, each where it starts, in a world of one dimension that has those and no other
     * (a set that is not ported is none of the world's: Stand.onlySets; of the ported structures those are listed
     * whose set has a structure with a biome of the dimension) - for two seeds, the first
     * starts of each structure in rings around the origin. Of every site:
     *   - what starts in the squares of 16 x 16 chunks a task at the site is handed (the chunks eight
     *     before and eleven behind the area's first): every start as the tag a chunk saves it as, as text
     *   - the area of 4 x 4 chunks with the start's chunk at (1, 1): its terrain, then its inner four
     *     decorated - (1, 1), (2, 1), (1, 2), (2, 2), the order of src/worldgen - by the generator's own
     *     applyBiomeDecoration, structures and features - and after each, the next long of the region's
     *     source (WorldGenRegion.getRandom); then what each of the sixteen chunks has become
     *     (WorldgenFeatures.chunkState) and the entities put into it: what each is, and where.
     */
    static void sites(WorldgenGolden.Out o, RegistryAccess registries, String preset) throws Exception {
        java.nio.file.Path list = WorldgenRef.out.resolve("ported_structures.txt");
        List<String> all = java.nio.file.Files.exists(list) ? java.nio.file.Files.readAllLines(list) : List.of();
        Registry<Structure> registry = registries.lookupOrThrow(Registries.STRUCTURE);
        // (The dimension's own: a structure of a set that the dimension has, whether it starts there itself or not.)
        var inDimension = new WorldgenGolden.ChunkMaker(WorldgenRef.world(registries, WorldgenRef.SEED_A, preset)).generator.getBiomeSource().possibleBiomes();
        java.util.Set<String> ofDimension = new java.util.HashSet<>();
        registries.lookupOrThrow(Registries.STRUCTURE_SET).listElements().forEach(set -> {
            if (set.value().structures().stream().anyMatch(entry -> entry.structure().value().biomes().stream().anyMatch(inDimension::contains)))
                for (var entry : set.value().structures()) ofDimension.add(strip(entry.structure().getRegisteredName()));
        });
        List<String> ported = new ArrayList<>();
        for (String name : all)
            if (ofDimension.contains(name)) ported.add(name);
        o.i32(ported.size());
        for (String name : ported) o.str(name);
        if (ported.isEmpty()) {
            o.i32(0);
            o.i32(0);  // (and no wide sites)
            return;
        }
        java.util.Set<String> sets = portedSets(registries, all);
        final int per = WorldgenFeatures.env("WORLDGEN_SITES", 2), radius = WorldgenFeatures.env("WORLDGEN_RADIUS", 1200);
        long[] seeds = {WorldgenRef.SEED_A, WorldgenRef.SEED_B};
        List<Object[]> found = new ArrayList<>();  // seed, structure, cx, cz
        for (long seed : seeds) {
            WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(WorldgenRef.world(registries, seed, preset), true);
            stand.onlySets = sets;
            stand.starts(0, 0);
            // (A structure none of whose biomes is the overworld's - the nether's ruined portal, which shares a set
            // with the others - starts nowhere: it is not looked for.)
            var possible = stand.maker.generator.getBiomeSource().possibleBiomes();
            List<String> wanted = new ArrayList<>();
            for (String name : ported)
                if (registry.getValue(net.minecraft.resources.Identifier.withDefaultNamespace(name)).biomes().stream().anyMatch(possible::contains)) wanted.add(name);
            Map<String, Integer> have = new TreeMap<>();
            // WORLDGEN_SITES_AT=<seed>:<structure>:<chunk x>:<chunk z>,...: sites of one's own choosing (with WORLDGEN_SITES=0,
            // no others, and nothing is looked for).
            for (String spec : System.getenv().getOrDefault("WORLDGEN_SITES_AT", "").split(","))
                if (!spec.isEmpty() && Long.parseLong(spec.split(":")[0]) == seed)
                    found.add(new Object[] {seed, spec.split(":")[1], Integer.parseInt(spec.split(":")[2]), Integer.parseInt(spec.split(":")[3])});
            for (int ring = 0; per > 0 && ring <= radius && have.values().stream().filter(n -> n >= per).count() < wanted.size(); ++ring) {
                if (ring % 50 == 0 && ring > 0) System.err.println("worldgen: golden structures: " + ring + " chunks out in the world " + seed + ": " + wanted.stream().filter(n -> have.getOrDefault(n, 0) < per).toList() + " are wanting");
                stand.started.clear();  // (what started in the rings before is no use to the next, and a rare one lies behind many)
                for (int x = -ring; x <= ring; ++x)
                    for (int z = -ring; z <= ring; ++z) {
                        if (Math.max(Math.abs(x), Math.abs(z)) != ring) continue;
                        boolean any = false;
                        // (A set of which enough was found of everything adds nothing: most of what may start does so in these.)
                        for (Holder<StructureSet> set : stand.state.possibleStructureSets())
                            any |= set.value().structures().stream().anyMatch(e -> {
                                String name = strip(e.structure().getRegisteredName());
                                return wanted.contains(name) && have.getOrDefault(name, 0) < per;
                            }) && set.value().placement().isStructureChunk(stand.state, x, z);
                        if (!any) continue;
                        for (var e : stand.starts(x, z).getAllStarts().entrySet()) {
                            String name = strip(registry.getKey(e.getKey()).toString());
                            if (have.merge(name, 1, Integer::sum) <= per) found.add(new Object[] {seed, name, x, z});
                        }
                    }
            }
            System.err.println("worldgen: golden structures: " + wanted.size() + " structures were looked for in the world " + seed + " (" + preset + "): " + have);
            for (String name : wanted)
                if (per > 0 && have.getOrDefault(name, 0) < per)
                    WorldgenRef.problem("within " + radius + " chunks of the origin of the world " + seed + " there are " + have.getOrDefault(name, 0) + " starts of " + name);
        }
        o.i32(found.size());
        int starts = 0, entities = 0;
        for (Object[] site : found) {
            long seed = (Long) site[0];
            int cx = (Integer) site[2], cz = (Integer) site[3], x0 = cx - 1, z0 = cz - 1;
            // (a stand a site: what it made for one is no use to the next)
            WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(WorldgenRef.world(registries, seed, preset), true);
            stand.onlySets = sets;
            var context = new net.minecraft.world.level.levelgen.structure.pieces.StructurePieceSerializationContext(registries, stand.level.server.templates);
            o.i64(seed);
            o.str((String) site[1]);
            o.i32(cx);
            o.i32(cz);
            int sx0 = (x0 - 8) >> 4, sx1 = (x0 + 11) >> 4, sz0 = (z0 - 8) >> 4, sz1 = (z0 + 11) >> 4;
            for (int v : new int[] {sx0, sz0, sx1, sz1}) o.i32(v);
            WorldgenGolden.Out squares = new WorldgenGolden.Out();
            int count = 0;
            for (int sx = sx0; sx <= sx1; ++sx)
                for (int sz = sz0; sz <= sz1; ++sz)
                    for (int x = sx * 16; x < sx * 16 + 16; ++x)
                        for (int z = sz * 16; z < sz * 16 + 16; ++z) {
                            ProtoChunk chunk = stand.starts(x, z);
                            List<Map.Entry<Structure, StructureStart>> here = new ArrayList<>();
                            here.addAll(chunk.getAllStarts().entrySet());
                            here.sort(Comparator.comparingInt(e -> registry.getId(e.getKey())));
                            for (var e : here) {
                                squares.i32(x);
                                squares.i32(z);
                                squares.i32(registry.getId(e.getKey()));
                                squares.str(brief(seed + " " + x + " " + z + " " + registry.getId(e.getKey()), e.getValue().createTag(context, chunk.getPos()).toString()));
                                ++count;
                            }
                        }
            o.i32(count);
            for (byte b : squares.bytes()) o.u8(b);
            starts += count;
            for (int dz = 0; dz < 4; ++dz)
                for (int dx = 0; dx < 4; ++dx) stand.terrain(x0 + dx, z0 + dz);
            for (int i = 0; i < 4; ++i) {
                stand.decorate(x0 + 1 + (i & 1), z0 + 1 + (i >> 1));
                // (where the region's source stands after it: whatever a decoration drew from it - for the
                // mobs it made too - the next thing to ask would go on from here)
                o.i64(stand.last.getRandom().nextLong());
            }
            for (int dz = 0; dz < 4; ++dz)
                for (int dx = 0; dx < 4; ++dx) entities += chunk(o, stand, x0 + dx, z0 + dz);
            System.err.println("worldgen: golden structures: " + site[1] + " at " + cx + ", " + cz + " of the world " + seed + ": " + count + " starts around");
        }
        System.err.println("worldgen: golden structures: " + found.size() + " sites of " + ported.size() + " structures, " + starts + " starts, " + entities + " entities");
        wide(o, registries, preset, sets, found);
    }

    /** What a chunk has become (WorldgenFeatures.chunkState), and the entities put into it: what each is, and where. */
    static int chunk(WorldgenGolden.Out o, WorldgenFeatures.Stand stand, int cx, int cz) throws Exception {
        ProtoChunk chunk = stand.chunks.get(WorldgenFeatures.Stand.key(cx, cz));
        WorldgenFeatures.chunkState(o, stand, chunk);
        o.i32(chunk.getEntities().size());
        for (net.minecraft.nbt.CompoundTag entity : chunk.getEntities()) {
            o.str(entity.getStringOr("id", ""));
            var pos = entity.getListOrEmpty("Pos");
            for (int i = 0; i < 3; ++i) o.f64(pos.getDoubleOr(i, Double.NaN));
            var rotation = entity.getListOrEmpty("Rotation");
            // (An end city's shulker is made and put in place, never turned: it keeps the yaw LivingEntity's
            // constructor drew from the entity's own source, which no seed makes - NaN, which is not compared.)
            boolean own = entity.getStringOr("id", "").equals("minecraft:shulker");
            for (int i = 0; i < 2; ++i) o.f32(own && i == 0 ? Float.NaN : rotation.getFloatOr(i, Float.NaN));
        }
        return chunk.getEntities().size();
    }

    /**
     * A start's tag as the script holds it: the text, or - of a start of many pieces - how long the text is and a
     * number made of it. (WORLDGEN_TEXTS=<directory>: every such text is written there, under what it is the tag
     * of, for whoever looks for where two part.)
     */
    static String brief(String what, String text) throws Exception {
        if (text.length() <= 2048) return text;
        String texts = System.getenv("WORLDGEN_TEXTS");
        if (texts != null && !texts.isEmpty()) {
            java.nio.file.Files.createDirectories(java.nio.file.Path.of(texts));
            java.nio.file.Files.writeString(java.nio.file.Path.of(texts, "vanilla " + what + ".txt"), text.replace("},{", "},\n{") + "\n");
        }
        long h = 0xcbf29ce484222325L;
        for (byte b : text.getBytes(java.nio.charset.StandardCharsets.UTF_8)) h = (h ^ (b & 0xFF)) * 0x100000001b3L;
        return "#" + Long.toHexString(h) + ":" + text.length();
    }

    /** The structures whose pieces reach further than the four chunks a site decorates. */
    static final List<String> WIDE = List.of("mineshaft", "mineshaft_mesa", "ocean_ruin_cold", "ocean_ruin_warm", "trail_ruins", "ancient_city", "trial_chambers", "pillager_outpost",
        "abandoned_camp_forest", "abandoned_camp_taiga", "village_plains", "village_desert", "village_savanna",
        "village_snowy", "village_taiga", "stronghold", "monument", "mansion", "fortress", "bastion_remnant", "end_city");

    /**
     * Of every structure of WIDE that is ported, the first site of each world once more, and wide: a square of
     * WORLDGEN_WIDE (3) areas of 4 x 4 chunks a side, the areas where src/world/gen_pipeline.hpp has them and the
     * start in the middle one - its terrain, then every chunk of it that an area wholly inside the square has in
     * its middle decorated, in the pipeline's order (order()): pass by pass, area by area. Of each of those chunks,
     * where it is and the next long of the region's source after it; then what every chunk of the square has become.
     */
    static void wide(WorldgenGolden.Out o, RegistryAccess registries, String preset, java.util.Set<String> sets, List<Object[]> found) throws Exception {
        final int n = WorldgenFeatures.env("WORLDGEN_WIDE", 3);
        List<Object[]> sites = new ArrayList<>();
        java.util.Set<String> seen = new java.util.HashSet<>();
        for (Object[] site : found)
            if (WIDE.contains((String) site[1]) && seen.add(site[0] + " " + site[1])) sites.add(site);
        // An end city's ship - the elytra in its frame, its chests, its ender chest, the dragon's head - lies seventy
        // blocks and more out from the bridge it hangs off: of the first city of each world that has one, the square once
        // more, around the ship.
        java.util.Set<Long> shipped = new java.util.HashSet<>();
        for (Object[] site : found) {
            long seed = (Long) site[0];
            if (!"end_city".equals(site[1]) || shipped.contains(seed)) continue;
            WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(WorldgenRef.world(registries, seed, preset), true);
            stand.onlySets = sets;
            var context = new net.minecraft.world.level.levelgen.structure.pieces.StructurePieceSerializationContext(registries, stand.level.server.templates);
            for (StructureStart start : stand.starts((Integer) site[2], (Integer) site[3]).getAllStarts().values())
                for (StructurePiece piece : start.getPieces())
                    if (!shipped.contains(seed) && piece.createTag(context).getStringOr("Template", "").equals("ship")) {
                        BoundingBox box = piece.getBoundingBox();
                        sites.add(new Object[] {seed, "end_city", (box.minX() + box.maxX()) / 2 >> 4, (box.minZ() + box.maxZ()) / 2 >> 4});
                        shipped.add(seed);
                    }
        }
        // WORLDGEN_WIDE_AT=<seed>:<structure>:<chunk x>:<chunk z>,...: wide sites of one's own choosing, for looking into
        // a place where a server's world and src/worldgen part ways.
        for (String spec : System.getenv().getOrDefault("WORLDGEN_WIDE_AT", "").split(","))
            if (!spec.isEmpty()) {
                String[] part = spec.split(":");
                sites.add(new Object[] {Long.parseLong(part[0]), part[1], Integer.parseInt(part[2]), Integer.parseInt(part[3])});
            }
        o.i32(sites.size());
        int decorated = 0, entities = 0;
        for (Object[] site : sites) {
            long seed = (Long) site[0];
            int cx = (Integer) site[2], cz = (Integer) site[3];
            int x0 = Math.floorDiv(cx, 4) * 4 - 4 * (n / 2), z0 = Math.floorDiv(cz, 4) * 4 - 4 * (n / 2), side = 4 * n;
            WorldgenFeatures.Stand stand = new WorldgenFeatures.Stand(WorldgenRef.world(registries, seed, preset), true);
            stand.onlySets = sets;
            o.i64(seed);
            o.str((String) site[1]);
            o.i32(x0);
            o.i32(z0);
            o.i32(n);
            for (int dz = 0; dz < side; ++dz)
                for (int dx = 0; dx < side; ++dx) stand.terrain(x0 + dx, z0 + dz);
            List<int[]> chunks = new ArrayList<>();
            for (int dz = 0; dz < side; ++dz)
                for (int dx = 0; dx < side; ++dx) {
                    int x = x0 + dx, z = z0 + dz, pass = pass(x, z);
                    // (the area of its pass that has the chunk in its middle: is all of it in the square?)
                    int ax = Math.floorDiv(x - SHIFT_X[pass], 4) * 4 + SHIFT_X[pass], az = Math.floorDiv(z - SHIFT_Z[pass], 4) * 4 + SHIFT_Z[pass];
                    if (ax >= x0 && az >= z0 && ax + 4 <= x0 + side && az + 4 <= z0 + side) chunks.add(new int[] {x, z});
                }
            chunks.sort(Comparator.comparingLong(c -> order(c[0], c[1])));
            o.i32(chunks.size());
            for (int[] c : chunks) {
                stand.decorate(c[0], c[1]);
                o.i32(c[0]);
                o.i32(c[1]);
                o.i64(stand.last.getRandom().nextLong());
            }
            decorated += chunks.size();
            for (int dz = 0; dz < side; ++dz)
                for (int dx = 0; dx < side; ++dx) entities += chunk(o, stand, x0 + dx, z0 + dz);
            System.err.println("worldgen: golden structures: " + site[1] + " at " + cx + ", " + cz + " of the world " + seed + ", wide: " + chunks.size() + " chunks decorated");
        }
        System.err.println("worldgen: golden structures: " + sites.size() + " wide sites, " + decorated + " chunks decorated, " + entities + " entities");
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
        var context = new net.minecraft.world.level.levelgen.structure.pieces.StructurePieceSerializationContext(stand.world.registries(), stand.level.server.templates);
        Registry<Structure> registry = stand.world.registries().lookupOrThrow(Registries.STRUCTURE);
        List<ProtoChunk> chunks = new ArrayList<>();
        for (ProtoChunk chunk : stand.started.values()) {
            if (!chunk.getEntities().isEmpty() || !chunk.getAllReferences().isEmpty() || !chunk.getAllStarts().isEmpty()) chunks.add(chunk);
        }
        chunks.sort(Comparator.<ProtoChunk>comparingInt(c -> c.getPos().x()).thenComparingInt(c -> c.getPos().z()));
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGSTRU00");
        o.i32(chunks.size());
        for (ProtoChunk chunk : chunks) {
            o.i32(chunk.getPos().x());
            o.i32(chunk.getPos().z());
            List<Map.Entry<Structure, StructureStart>> starts = new ArrayList<>(chunk.getAllStarts().entrySet());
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
