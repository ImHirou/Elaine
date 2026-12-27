// SPDX-License-Identifier: GPL-3.0-or-later
// blocks.bin, "WGBLOCK1": where every block there is can stay (BlockState.canSurvive), and what becomes of it beside another
// (BlockState.updateShape) - the methods themselves, asked in worlds drawn at random.
//
// The golden script of features (WorldgenSurvive.golden, WorldgenShape.golden) asks this of what the jar's features and templates
// place. A data pack's may place any block, and then the block's own rule is asked: src/world/stay.hpp and
// src/worldgen/shape_rules.hpp, which tests/unit/block_rules_test.cpp holds to this.
//
//   telling   states that a rule is likely to tell apart
//   states    of each block at most eight, spread over all it has: the state, then a byte - 1: what canSurvive answered is here,
//             2: what updateShape did - and of 128 worlds the answers a bit each; of 192 the shapes, folded into one number
//
// A world is what WorldgenShape draws: the blocks within one of the place and two above and below it, one half of the time a state
// of the same block, of one that tells or any at all; how light it is; a direction. What asks more than such a world can say is
// left out, by that byte.

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.util.RandomSource;
import net.minecraft.world.level.LevelReader;
import net.minecraft.world.level.block.Block;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.level.block.state.properties.BlockStateProperties;

final class WorldgenBlocks {
    private WorldgenBlocks() {}

    static final int STAYS = 128, SHAPES = 192;

    static List<BlockState> telling() {
        List<BlockState> out = new ArrayList<>();
        for (Block block : new Block[] {
                 Blocks.AIR, Blocks.CAVE_AIR, Blocks.WATER, Blocks.LAVA, Blocks.STONE, Blocks.GRASS_BLOCK, Blocks.DIRT, Blocks.SAND, Blocks.FARMLAND,
                 Blocks.ICE, Blocks.FROSTED_ICE, Blocks.MYCELIUM, Blocks.CLAY, Blocks.CACTUS, Blocks.SUGAR_CANE, Blocks.MOSS_BLOCK, Blocks.MAGMA_BLOCK,
                 Blocks.SOUL_SAND, Blocks.NETHERRACK, Blocks.CRIMSON_NYLIUM, Blocks.END_STONE, Blocks.JUNGLE_LOG, Blocks.OAK_LOG, Blocks.OAK_PLANKS,
                 Blocks.MANGROVE_LEAVES, Blocks.OAK_FENCE, Blocks.OAK_FENCE_GATE, Blocks.COBBLESTONE_WALL, Blocks.GLASS, Blocks.OAK_SLAB, Blocks.HOPPER,
                 Blocks.OBSIDIAN, Blocks.NETHER_PORTAL, Blocks.PUMPKIN, Blocks.MELON, Blocks.SNOW_BLOCK, Blocks.BUBBLE_COLUMN, Blocks.BIG_DRIPLEAF,
                 Blocks.BIG_DRIPLEAF_STEM, Blocks.CHORUS_PLANT, Blocks.CHORUS_FLOWER, Blocks.TRIPWIRE, Blocks.PALE_MOSS_CARPET, Blocks.SKELETON_SKULL})
            out.add(block.defaultBlockState());
        out.add(Blocks.WATER.defaultBlockState().setValue(BlockStateProperties.LEVEL, 3));
        out.add(Blocks.SNOW.defaultBlockState().setValue(BlockStateProperties.LAYERS, 8));
        for (Direction way : Direction.Plane.HORIZONTAL) {
            out.add(Blocks.REPEATER.defaultBlockState().setValue(BlockStateProperties.HORIZONTAL_FACING, way).setValue(BlockStateProperties.POWERED, true));
            out.add(Blocks.TRIPWIRE_HOOK.defaultBlockState().setValue(BlockStateProperties.HORIZONTAL_FACING, way));
        }
        for (Direction way : Direction.values()) {
            out.add(Blocks.PISTON.defaultBlockState().setValue(BlockStateProperties.FACING, way).setValue(BlockStateProperties.EXTENDED, true));
            out.add(Blocks.STICKY_PISTON.defaultBlockState().setValue(BlockStateProperties.FACING, way).setValue(BlockStateProperties.EXTENDED, true));
        }
        return out;
    }

    /** Asked once the game is loaded with no pack but its own, whose tags are bound then (WorldgenPacks). `world`: none is looked at. */
    static int golden(Path file, WorldgenRef.World world) throws Exception {
        int states = Block.BLOCK_STATE_REGISTRY.size();
        List<BlockState> telling = telling();
        WorldgenGolden.Out o = new WorldgenGolden.Out();
        o.magic("WGBLOCK1");
        o.i32(telling.size());
        for (BlockState state : telling) o.i32(Block.getId(state));
        TreeSet<Integer> ids = new TreeSet<>();
        for (Block block : BuiltInRegistries.BLOCK) {
            List<BlockState> all = block.getStateDefinition().getPossibleStates();
            for (int i = 0; i < 8; ++i) ids.add(Block.getId(all.get((int) ((long) i * (all.size() - 1) / 7))));
        }
        o.i32(ids.size());
        int noStay = 0, noShape = 0;
        for (int id : ids) {
            BlockState state = Block.stateById(id);
            int first = Block.getId(state.getBlock().getStateDefinition().getPossibleStates().getFirst());
            int count = state.getBlock().getStateDefinition().getPossibleStates().size();
            byte[] answers = new byte[STAYS / 8];
            long fold = 0xcbf29ce484222325L;
            boolean stays = true, shapes = true;
            WorldgenSurvive.Probe probe = new WorldgenSurvive.Probe();
            // (updateShape asks a repeater's level, and a scaffolding's, whose side it is on: the server's.)
            LevelReader level = (LevelReader) java.lang.reflect.Proxy.newProxyInstance(WorldgenBlocks.class.getClassLoader(), new Class<?>[] {LevelReader.class},
                (self, method, args) -> method.getName().equals("isClientSide") ? (Object) Boolean.FALSE : probe.invoke(self, method, args));
            for (int trial = 0; trial < SHAPES; ++trial) {
                WorldgenSurvive.Mix mix = new WorldgenSurvive.Mix((long) id * 1000003L + trial);
                java.util.function.Supplier<BlockState> pick = () -> {
                    long r = mix.next();
                    int kind = (int) (r & 3);
                    long n = r >>> 2;
                    return kind == 0 ? Block.stateById(first + (int) (n % count))
                                     : kind == 3 ? Block.stateById((int) (n % states)) : telling.get((int) (n % telling.size()));
                };
                probe.light = (mix.next() & 1) != 0 ? 15 : 0;
                probe.rest = pick.get();
                probe.blocks.clear();
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -2; dy <= 2; ++dy)
                        for (int dz = -1; dz <= 1; ++dz) probe.blocks.put(WorldgenSurvive.AT.offset(dx, dy, dz), pick.get());
                Direction direction = Direction.values()[(int) ((mix.next() >>> 1) % 6)];
                WorldgenShape.Ticks ticks = new WorldgenShape.Ticks();
                ticks.has = (mix.next() & 1) != 0;
                // (Whoever asks whether it can stay asks it of a place where something else is still.)
                if (trial < STAYS && stays) {
                    Boolean answer = probe.survives(state);
                    if (answer == null) stays = false;
                    else if (answer) answers[trial >> 3] |= (byte) (1 << (trial & 7));
                }
                if (!shapes) continue;
                probe.blocks.put(WorldgenSurvive.AT, state);
                probe.entity = false;
                BlockPos beside = WorldgenSurvive.AT.relative(direction);
                BlockState made;
                try {
                    made = state.updateShape(level, ticks.access, WorldgenSurvive.AT, direction, beside, probe.blocks.get(beside), RandomSource.create(0L));
                } catch (RuntimeException | Error e) {
                    shapes = false;
                    continue;
                }
                if (ticks.elsewhere) shapes = false;
                if (probe.entity) ticks.asked.add(1 << 21);
                fold = WorldgenGolden.fnv(fold, Block.getId(made));
                fold = WorldgenGolden.fnv(fold, ticks.asked.size());
                for (int tick : ticks.asked) fold = WorldgenGolden.fnv(fold, tick);
            }
            if (!stays) ++noStay;
            if (!shapes) ++noShape;
            o.i32(id);
            o.u8((stays ? 1 : 0) | (shapes ? 2 : 0));
            for (byte b : answers) o.u8(b & 0xFF);
            o.i64(fold);
        }
        System.err.println("worldgen: golden blocks: " + ids.size() + " states of every block; left out: " + noStay + " that ask more than a world of blocks says "
            + "whether they can stay, " + noShape + " what they are beside another");
        return o.save(file);
    }
}
