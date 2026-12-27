// SPDX-License-Identifier: GPL-3.0-or-later
// mcgen worldgen_packs, of its biomes: what a generator makes of all that its biomes name - what FeatureOrder (src/worldgen/biomes.cpp)
// and the reader of biomes (src/server/packs/read/biomes.cpp) are held to with a pack.
//
// WorldgenPacks calls it once a pack, with the worlds it has made of it. It makes no chunk, reads nothing but what is loaded, and writes
// <out dir>/<name>.order.json:
//
//   {"<world>": {
//      "biomes":   BiomeSource.possibleBiomes, by their names, in the order of that set - by which FeatureSorter goes
//      "steps":    ChunkGenerator.featuresPerStep: of each step the placed features by their names, "" one that is written out
//      "wrong":    in the place of "steps", what vanilla says where they have no order (FeatureSorter: "Feature order cycle found...")
//      "of":       by biome {
//          "features": of each of its steps where its features stand in "steps"
//          "more":     [step, index] of what hasFeature says yes to, and is not among those
//          "meal":     getBoneMealFeatures, by the names of the features
//          "carvers":  getCarvers, by their names, "" one that is written out
//      }}}

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.function.Supplier;
import net.minecraft.core.Holder;
import net.minecraft.core.RegistryAccess;
import net.minecraft.core.registries.Registries;
import net.minecraft.world.level.biome.Biome;
import net.minecraft.world.level.biome.BiomeGenerationSettings;
import net.minecraft.world.level.biome.FeatureSorter;
import net.minecraft.world.level.chunk.ChunkGenerator;

final class WorldgenOrder {
    private WorldgenOrder() {}

    static JsonObject of(RegistryAccess registries, ChunkGenerator generator) throws Exception {
        var placed = registries.lookupOrThrow(Registries.PLACED_FEATURE);
        var features = registries.lookupOrThrow(Registries.FEATURE);
        JsonObject root = new JsonObject();
        JsonArray names = new JsonArray();
        for (Holder<Biome> biome : generator.getBiomeSource().possibleBiomes()) names.add(biome.getRegisteredName());
        root.add("biomes", names);
        List<FeatureSorter.StepFeatureData> steps;
        try {
            steps = (List<FeatureSorter.StepFeatureData>) ((Supplier<?>) WorldgenRef.field(generator, "featuresPerStep")).get();
        } catch (IllegalStateException e) {
            root.addProperty("wrong", e.getMessage());
            return root;
        }
        JsonArray all = new JsonArray();
        for (FeatureSorter.StepFeatureData step : steps) {
            JsonArray of = new JsonArray();
            for (var feature : step.features()) of.add(placed.getResourceKey(feature).map(k -> k.identifier().toString()).orElse(""));
            all.add(of);
        }
        root.add("steps", all);
        JsonObject by = new JsonObject();
        for (Holder<Biome> biome : generator.getBiomeSource().possibleBiomes()) {
            BiomeGenerationSettings its = generator.getBiomeGenerationSettings(biome);
            JsonArray own = new JsonArray(), more = new JsonArray(), meal = new JsonArray(), carvers = new JsonArray();
            for (int s = 0; s < steps.size(); ++s) {
                Set<Integer> here = new HashSet<>();
                JsonArray indices = new JsonArray();
                if (s < its.features().size())
                    for (var feature : its.features().get(s)) {
                        int index = steps.get(s).indexMapping().applyAsInt(feature.value());
                        indices.add(index);
                        here.add(index);
                    }
                own.add(indices);
                for (int i = 0; i < steps.get(s).features().size(); ++i)
                    if (!here.contains(i) && its.hasFeature(steps.get(s).features().get(i))) {
                        JsonArray at = new JsonArray();
                        at.add(s);
                        at.add(i);
                        more.add(at);
                    }
            }
            for (var feature : its.getBoneMealFeatures()) meal.add(features.getResourceKey(feature).map(k -> k.identifier().toString()).orElse(""));
            for (var carver : its.getCarvers()) carvers.add(carver.unwrapKey().map(k -> k.identifier().toString()).orElse(""));
            JsonObject of = new JsonObject();
            of.add("features", own);
            of.add("more", more);
            of.add("meal", meal);
            of.add("carvers", carvers);
            by.add(biome.getRegisteredName(), of);
        }
        root.add("of", by);
        return root;
    }

    /** The orders of all the worlds of a pack. (One that vanilla cannot be asked about leaves the others to be asked.) */
    static void write(Path out, String name, RegistryAccess registries, List<WorldgenPacks.Generator> worlds) throws IOException {
        JsonObject root = new JsonObject();
        for (WorldgenPacks.Generator world : worlds) {
            try {
                root.add(world.name(), of(registries, world.generator()));
            } catch (Exception | StackOverflowError e) {
                root.addProperty(world.name(), String.valueOf(e));
                System.err.println("worldgen_packs: " + name + ": the order of " + world.name() + ": " + e);
            }
        }
        Files.writeString(out.resolve(name + ".order.json"), root.toString() + "\n");
    }
}
