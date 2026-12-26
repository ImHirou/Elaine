// SPDX-License-Identifier: GPL-3.0-or-later
// The game, as a loot table that is read while the server runs asks it (LootLevel), and where the game asks such a table:
// Game::Tables.
//
// Who draws from a table does it in one of two ways. The game itself - a block that breaks, a mob that dies, a chest that is
// opened - draws from the jar's by a number, out of rows (server/items/loot.cpp). A line that names a table, and whatever a data
// pack has, is run as it is written, with everything vanilla's context has. The two meet where a pack has put a table in the
// place of one of the jar's: `Tables::changed` is asked before the rows are, which is one comparison while no pack does that.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "server/game.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/library.hpp"
#include "server/shared.hpp"
#include "worldgen/random.hpp"

namespace server {

struct Game::Tables {
    struct Level;  // LootLevel (loot_level.cpp)

    // A context in this game, with its level and its source. It stays where it is made.
    class Asked {
      public:
        explicit Asked(Game& game);
        ~Asked();
        Asked(const Asked&) = delete;
        Asked& operator=(const Asked&) = delete;

        // LootContext.Builder.create: by a seed that is not nought, else by the table's random sequence, if it has one - the
        // server's, held until this is gone (server/shared.hpp) -, else the level's own source, which is what it draws from
        // until this is said.
        void draws_of(const LootTable& table, i64 seed = 0);

        void origin(double x, double y, double z) {
            ctx.has_origin = true, ctx.origin[0] = x, ctx.origin[1] = y, ctx.origin[2] = z;
        }
        void origin(const double (&at)[3]) { origin(at[0], at[1], at[2]); }
        void middle_of(proto::BlockPos pos) { origin(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5); }  // Vec3.atCenterOf
        void who(LootTarget as, u32 row);                                                       // (kNone: nobody)
        void block(proto::BlockPos pos, world::BlockState state);  // BLOCK_STATE, and BLOCK_ENTITY if there is one
        // What a block of that state at `pos` makes itself (BlockBehaviour.getDrops of a shulker box, of a decorated pot).
        void drops_of_block();
        // A map to a structure was asked for whose place nobody has looked for yet (LootLevel::make_map): the stack is as it was.
        bool wants_maps() const;

      private:
        friend struct Tables;
        struct Source;
        std::unique_ptr<Level> level_;
        std::unique_ptr<Source> source_;

      public:
        LootContext ctx;
    };

    // ---- what a line asks
    // ExecuteCommand.checkCustomPredicate: `execute if predicate`. In the game of the source's level.
    static bool holds(Game& g, const LootCondition& condition, const cmd::Source& source);
    // EntitySelectorOptions, "predicate": is it so of whoever is in this row? A name there is no predicate of: nobody is anything
    // with that, whichever way round it is asked.
    static bool selects(Game& g, std::string_view predicate, bool inverted, u32 row);

    // ---- where the game draws
    // Is any of the jar's tables another with the packs this game has?
    static bool any_changed(Game& g) {
        return UNLIKELY(g.tables_version_ != g.library_->version || !g.tables_changed_.empty()) && look_again(g);
    }
    // The table to run in the place of a row of gen::loot::kTables, or of one by its place among the jar's; null: the row is
    // right.
    static const LootTable* in_place_of(Game& g, u32 jar_table);
    static const LootTable* in_place_of_row(Game& g, u32 row);
    // Whatever is called that: a pack's, or one of the jar's that the rows have no name for (`rows`: they have one). Null: the
    // rows are to be asked, or there is none.
    static const LootTable* named(Game& g, std::string_view id, bool rows);

    // Block.getDrops, and Block.dropFromBlockInteractLootTable (`interact`: `breaker` is INTERACTING_ENTITY).
    static void block(Game& g, const LootTable& table, world::BlockState state, proto::BlockPos pos, const ItemStack& tool,
                      u32 breaker, bool interact, const float* radius, std::vector<ItemStack>& out);
    static void death(Game& g, const LootTable& table, u32 row, const DamageSource& source, u32 player, i64 seed,
                      std::vector<ItemStack>& out);
    static void of_mob(Game& g, const LootTable& table, u32 row, const ItemStack* tool, std::vector<ItemStack>& out);
    static void fishing(Game& g, const LootTable& table, u32 hook, const double (&at)[3], const ItemStack& rod, float luck,
                        std::vector<ItemStack>& out);
    // Game::roll_table and Game::fill_loot, of a table that is no row. fill: `opener` - unpackLootTable(player), whose luck it is
    // and who is THIS_ENTITY. False: it makes a map whose place is looked for (`may_wait`), and nothing was filled.
    static void roll(Game& g, const LootTable& table, LootDraws by, const proto::BlockPos* at, i64 seed,
                     std::vector<ItemStack>& out);
    static bool fill(Game& g, const LootTable& table, i64 seed, proto::BlockPos pos, ItemStack* slots, u32 n, bool one,
                     u32 opener = kNone, bool may_wait = false);
    // ...as what loot.hpp hands out: no more than there is room for.
    static u32 as_drops(const std::vector<ItemStack>& stacks, loot::Drop* out);

    // ---- maps to structures (ExplorationMapFunction). Where one leads is a search, and a search is a worker's
    // (server/items/maps.cpp): a line that makes one is carried out when the places are known, a loop or some later, and so is a
    // container's filling. What is drawn meanwhile is not drawn: the table's sequence stands where it stood. Wherever else a
    // table asks for one - a block's, a mob's - its stack stays as it is.
    static constexpr usize kMostMaps = 16, kMostWaits = 64;  // of one line or container; of the lines and containers that wait
    struct MapPlace {
        LootLevel::MapWanted wanted;
        proto::BlockPos from{};
        bool done = false, found = false;
        i32 at[3] = {0, 0, 0};
        std::vector<u8> watery;
    };
    // The line of `in` is held until the places its maps lead to are known, and is then run again. False: nothing is looked for -
    // no map is wanted, they are too many, or this world has no structures -, and it is to be carried out as it is.
    static bool wait_for_maps(cmd::Invocation& in, Asked& asked);
    // ...the same of the container at `pos`: Game::unpack_loot is asked again.
    static bool wait_for_chest(Game& g, proto::BlockPos pos, Asked& asked);
    static bool chest_waits(Game& g, proto::BlockPos pos);
    static bool again(const Game& g);  // what is carried out now has waited: the places are known
    // The lines whose places are known by now, where a game's lines are run (Game::run); and when the server stops: they are not
    // done.
    static void run_lines(Game& g);
    static bool lines_ready(const Game& g);
    static void stop_lines(Game& g);
    // What is carried out from here on has not waited: another game's, that this one does in the middle of its own
    // (Game::ForAnother). What it was: to be given back.
    static const void* carrying_out(Game& g, const void* what);

    // ---- /loot and /compute (server/commands/loot.cpp)
    static i32 loot(cmd::Invocation& in);
    static i32 compute(cmd::Invocation& in);
    // ...and what `/data modify ... compute` puts there: an int or a float, as a tag (type, payload). False: Invocation::fail has
    // said why not.
    static bool computed(cmd::Invocation& in, base::ByteBuf& out);
    // What `/loot` drops, for a line that several games carry out (Game::line_stacks), and by which table it says it was.
    static bool drops(cmd::Invocation& in, std::vector<ItemStack>& out, std::string& table);
    static bool pack_drops(cmd::Invocation& in, std::vector<u8>& out);

    // What the command's source is, in a context: ORIGIN, and THIS_ENTITY if it is an entity.
    static void source_of(Asked& asked, const cmd::Source& source);
    // This game alone carries out the line of `in`: it may be put off.
    static bool alone(const cmd::Invocation& in);
    static constexpr std::string_view kTooMuch = "That is more to draw than one command may here";

  private:
    // What server/commands/commands.cpp has for every command (Game::Commands), for these two.
    struct Arguments {
        static bool entities(cmd::Invocation& in, std::string_view name, std::vector<u32>& slots);
        static bool players(cmd::Invocation& in, std::string_view name, std::vector<u32>& slots);
        static bool entity(cmd::Invocation& in, std::string_view name, u32& row);  // one whom the command only reads
        static bool self(cmd::Invocation& in, u32& row);
        static bool loaded_pos(cmd::Invocation& in, std::string_view name, proto::BlockPos& pos);
        static void position(const cmd::Invocation& in, std::string_view name, double (&out)[3]);
        static bool container(cmd::Invocation& in, proto::BlockPos pos);  // BlockItemAccessor.getContainer, of a target
        static i32 say(cmd::Invocation& in, u32 n, text::Text single, std::string_view multiple, const std::string* table);
    };

    static bool compute_from(cmd::Invocation& in, Asked& asked);

    friend struct TableWaits;
    struct Waiting;
    static bool look_again(Game& g);
    static bool wait(Game& g, std::unique_ptr<Waiting> what, Asked& asked);
    static void found(Game& g, entity::Handle which, const worldgen::Search& search);
};

}  // namespace server
