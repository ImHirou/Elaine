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

#include "item/patched.hpp"
#include "server/game.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/items/loot_table.hpp"
#include "server/packs/library.hpp"
#include "server/shared.hpp"
#include "worldgen/random.hpp"

namespace server {

namespace trades {
struct Stock;  // server/items/trade_stock.hpp
}

struct Game::Tables {
    struct Level;  // LootLevel (loot_level.cpp)

    // A context in this game, with its level and its source. It stays where it is made.
    // Who pays for what is asked in it (LootWork): the line that is run, together with all else it asks - or, where none is run,
    // a line's worth -; or the game, which draws by itself: a block that breaks, a mob that dies, a chest that is opened, each by
    // itself.
    enum Payer : u8 { kTheLine, kTheGame };
    class Asked {
      public:
        // (`purse`: who pays, where that is neither - what an enchantment asks is paid by all it does: Enchants::Purse.)
        Asked(Game& game, Payer payer, LootWork* purse = nullptr);
        ~Asked();
        Asked(const Asked&) = delete;
        Asked& operator=(const Asked&) = delete;

        // LootContext.Builder.create: by a seed that is not nought, else by the table's random sequence, if it has one - the
        // server's, taken out until this is gone (server/shared.hpp) -, else the level's own source, which is what it draws from
        // until this is said.
        void draws_of(const LootTable& table, i64 seed = 0) { draws_of(table.random_sequence, seed); }
        void draws_of(const std::string& sequence, i64 seed);  // ("": there is none)
        // ...a sequence that whoever asks has taken out, and puts back: for who draws twice from where it stands. It is left
        // where this has drawn it to, but where what is drawn is put off.
        void draws_lent(Shared::Taken& from);

        void origin(double x, double y, double z) {
            ctx.has_origin = true, ctx.origin[0] = x, ctx.origin[1] = y, ctx.origin[2] = z;
        }
        void origin(const double (&at)[3]) { origin(at[0], at[1], at[2]); }
        void middle_of(proto::BlockPos pos) { origin(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5); }  // Vec3.atCenterOf
        void who(LootTarget as, u32 row);                                                       // (kNone: nobody)
        void gone_one(LootTarget as, u32 type);  // ...of somebody who is not there any more, what it was
        void stands(u32 row, const double* at);  // where that one is, if it is not where the entity table has it (null: it is)
        void block(proto::BlockPos pos, world::BlockState state);  // BLOCK_STATE, and BLOCK_ENTITY if there is one
        // What a block of that state at `pos` makes itself (BlockBehaviour.getDrops of a shulker box, of a decorated pot).
        void drops_of_block();
        // A map to a structure was asked for whose place nobody has looked for yet (LootLevel::make_map): the stack is as it was.
        bool wants_maps() const;
        // What LootParams.Builder was given.
        void given(const loot::Params& all);
        // The block at `pos` is gone, and what stands there is what is left of it: `left`.
        void gone(proto::BlockPos pos, world::BlockState left);

      private:
        friend struct Tables;
        struct Source;
        std::unique_ptr<Level> level_;
        std::unique_ptr<Source> source_;
        LootWork* outer_;
        bool put_off_ = false;  // it waits for the places its maps lead to: nothing it has drawn was drawn

      public:
        LootContext ctx;
    };

    // One line of a command that is no part of a run - one that has waited (Game::do_command) -, as it runs: whatever it asks of
    // conditions, numbers, modifiers and tables, of however many entities and by however many names, is paid from this one
    // (kWorkOfALine), as a run's lines pay from Run::Purse. Where that comes to its end, and no handler has said so, it is said
    // to the source as the line is done. Without a source: what is no line's - the text of a book, a sign - and is paid from the
    // line, or the draw, that asks for it, if one does; else it has as much as a draw of the game's own.
    class Line {
      public:
        Line(Game& g, const cmd::Source* source);
        ~Line();
        Line(const Line&) = delete;
        Line& operator=(const Line&) = delete;

      private:
        Game& g_;
        const cmd::Source* source_;
        LootWork* outer_;
        LootWork work_{kWorkOfALine};
    };
    // The line that is run has asked more than it may: whom it means, and whether something is so, is not known to the end, and
    // nothing is done by half of it.
    static bool come_to_an_end(const Game& g) { return g.loot_work_ && g.loot_work_->spent; }
    // The line of `in` has: said in red, by who speaks for it. Nought.
    static i32 too_much(cmd::Invocation& in);

    // ---- what a line asks
    // ExecuteCommand.checkCustomPredicate: `execute if predicate`. In the game of the source's level.
    static bool holds(Game& g, const LootCondition& condition, const cmd::Source& source);
    // EntitySelectorOptions, "predicate": is it so of whoever is in this row? A name there is no predicate of: nobody is anything
    // with that, whichever way round it is asked.
    static bool selects(Game& g, std::string_view predicate, bool inverted, u32 row);

    // ---- numbers of a stack's own (item::Resolvable), in the block at `pos` that uses it
    // ResolvableInt.get(context, otherwise), ResolvableFloat.get: the number, or what is worked out by its name - with the block,
    // its entity and its middle, and the level's own source; `otherwise` where nothing is called that.
    static i32 resolved(Game& g, const item::Resolvable& n, proto::BlockPos pos, world::BlockState state, i32 otherwise);
    static float resolved(Game& g, const item::Resolvable& n, proto::BlockPos pos, world::BlockState state, float otherwise);

    // ItemStack.canBreakBlockInAdventureMode, canPlaceOnBlockInAdventureMode (`type`: CAN_BREAK, CAN_PLACE_ON): does what the
    // stack says name the block at `pos`? (No item says so of itself.) Player `pi`, whose click it is, pays for what is gone
    // through - or is told no.
    static bool names_block(Game& g, const ItemStack& stack, u32 type, proto::BlockPos pos, u32 pi = kNone);

    // ---- where the game draws
    // Is any of the jar's tables another with the packs this game has?
    static bool any_changed(Game& g) { return UNLIKELY(!g.library_->loot->tables_changed.empty()); }
    // The table to run in the place of a row of gen::loot::kTables, or of one by its place among the jar's; null: the row is
    // right.
    static const LootTable* in_place_of(Game& g, u32 jar_table);
    static const LootTable* in_place_of_row(Game& g, u32 row);
    static u32 jar_table_of_row(u32 row);  // by its place among the jar's tables; kNoTable: it is of none that has a name
    // Whatever is called that: a pack's, or one of the jar's that the rows have no name for (`rows`: they have one). Null: the
    // rows are to be asked, or there is none.
    static const LootTable* named(Game& g, std::string_view id, bool rows);

    // Block.getDrops, and Block.dropFromBlockInteractLootTable (`interact`: `breaker` is INTERACTING_ENTITY). `gone`: as
    // Game::block_drops.
    static void block(Game& g, const LootTable& table, world::BlockState state, proto::BlockPos pos, const ItemStack& tool,
                      u32 breaker, bool interact, const float* radius, bool gone, std::vector<ItemStack>& out);
    static void death(Game& g, const LootTable& table, u32 row, const DamageSource& source, u32 player, i64 seed,
                      std::vector<ItemStack>& out);
    // Game::roll_table, mob_loot, roll_fishing: LootTable.getRandomItems, by what is `given`. Without those that are nothing - or
    // with them (`empties`), for whoever looks at which is the first.
    static void roll(Game& g, const LootTable& table, LootDraws by, const loot::Params& given, i64 seed,
                     std::vector<ItemStack>& out, bool empties = false);
    // Game::fill_loot. `waits`: the container there may wait for the places its maps lead to (`by`: whose the maps are,
    // MapThrottle) - false: it does, and nothing was filled.
    static bool fill(Game& g, const LootTable& table, i64 seed, const loot::Params& given, ItemStack* slots, u32 n,
                     const proto::BlockPos* waits = nullptr, u32 by = kNone);

    // ---- maps to structures (ExplorationMapFunction). Where one leads is a search, and a search is a worker's
    // (server/items/maps.cpp): a line that makes one is carried out when the places are known, a loop or some later, and so is a
    // container's filling. What is drawn meanwhile is not drawn: the table's sequence stands where it stood. Wherever else a
    // table asks for one - a block's, a mob's - its stack is as where there is no such place.
    static constexpr usize kMostMaps = 16, kMostWaits = 64;  // of one line or container; of the lines and containers that wait
    // ExplorationMapFunction with `skip_existing_chunks` - "createReference" - makes what it finds a map's own: the next that
    // asks for the same finds another. So the places one run asks for are looked for one after the other, and are given out in
    // that order when it is run again.
    using MapPlace = LootLevel::MapPlace;
    // The line of `in` is held until the places its maps lead to are known, and is then run again. False: nothing is looked for -
    // no map is wanted, they are too many, or this world has no structures -, and it is to be carried out as it is. Where
    // somebody takes what comes of the line (Invocation::wanted) they are looked for here and now, as vanilla does, and the
    // handler is run again by who has called it (Invocation::again: Game::act) - who then says that it is over.
    static bool wait_for_maps(cmd::Invocation& in, Asked& asked);
    static void forget_at_once(Game& g);
    // ...the same of the container at `pos`: Game::unpack_loot is asked again.
    static bool wait_for_chest(Game& g, proto::BlockPos pos, Asked& asked, u32 by);
    static bool chest_waits(Game& g, proto::BlockPos pos);
    // AbstractVillager.addOffersFromTradeSet, of what data packs say of trades (server/items/trade_stock.hpp): what the merchant
    // in `row` comes to sell of that set, into `out`. A map among it is no line's and no container's to wait for, but its
    // merchant's (server/mobs/merchants.cpp): false - nothing was drawn, and the last of `places` is to be looked for first.
    // Those that are known are in it in the order they were asked for; when all is drawn it is let go of. `seed`: what a set
    // without a sequence is drawn by.
    static bool sell(Game& g, u32 row, const trades::Stock& stock, u32 set, i64 seed, std::shared_ptr<MerchantPlaces>& places,
                     item::Offers& out);
    static worldgen::Search search_of(Game& g, const MapPlace& p);
    // Who has clicked it, and how: it opens for them when it is filled (Game::wait_for_loot).
    static void opens_for(Game& g, proto::BlockPos pos, u32 pi, u32 hand, u32 face);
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
    static bool wait(Game& g, std::unique_ptr<Waiting> what, Asked& asked);
    static void look_for_next(Game& g, Waiting& what);
    static void leads_to(Game& g, MapPlace& p, const worldgen::Search& search);
    static void found(Game& g, entity::Handle which, const worldgen::Search& search);
};

// Where the maps lead that a merchant's set asks for: those that are known, and behind them the one that is looked for.
struct MerchantPlaces {
    std::vector<LootLevel::MapPlace> all;
};

}  // namespace server
