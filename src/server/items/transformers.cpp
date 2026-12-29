// SPDX-License-Identifier: GPL-3.0-or-later
// What an item makes of the block it is used on, where that is another block in its place:
// HoneycombItem.useOn (wax on copper) and BlockTransformer.transformBlock (26.4) - the axe that
// strips a log, scrapes copper a stage back and takes its wax off; and the honeycomb that a dispenser
// holds to copper, which is no use of the item's but a transform as well (TransformBlockDispenseBehavior).
//
// Where a data pack says something of the registry all of its entries are trees (server/packs/block_transformer.hpp), and what is
// said here of rows is of the jar's own.
//
// In 26.x an axe is no class: Item.useOn asks the stack for its BLOCK_TRANSFORMER component, which
// names an entry of the registry data/minecraft/block_transformer/ - a list of transforms, each a
// state provider, a sound and a particle. The tables are generated from those files (gen_game.py,
// block_transforms; world::block_transform reads them): every rule of the axe is "this block becomes that one with its
// properties" - or, the hoe's, "a block of this tag with air on it becomes this state" - and that is
// all the code below can run: the axe, the hoe, the honeycomb and the shovel (gen_game.PORTED_TRANSFORMERS). A rule
// whose result is a block the server cannot simulate (none is, today: gen_game.block_transforms keeps
// such a rule with nothing to become) does nothing. A door's transforms say that the new
// state is not to be asked of its neighbours first (update_from_neighbors: false - it would be
// made the other half's old block again): the half that was clicked is set, and the other
// half takes after it (DoorBlock.updateShape).
//
// Which transformer a stack has is item::transformer_of's to say, its patch's or its item's. What the transform says the tool
// wears by, it wears by (ItemStack.hurtAndBreak: Game::hurt_and_break, wear_stack) - but in the hand of a creative player.
#include "item/codec.hpp"
#include "item/tool.hpp"
#include "server/commands/run.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_level.hpp"
#include "server/items/state_level.hpp"
#include "server/packs/block_transformer.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;

// (Of a chunk that is in the world the maps that generation goes by are primed from its blocks: they say what the others say.)
i32 Game::Here::surface(u32 heightmap, i32 x, i32 z) {
    static constexpr u8 kAsACommandHasThem[] = {0, 0, 1, 1, 2, 3};
    const world::Chunk* const c = g.world_.find(x >> 4, z >> 4);
    return c && pay() ? Run::height(g, *c, kAsACommandHasThem[heightmap], x, z) : min_y;
}

namespace {

constexpr u32 kLevelEventWaxOn = 3003;  // LevelEvent.PARTICLES_AND_SOUND_WAX_ON

// ItemStack.has(type): the patch's word, else the item's.
bool has_component(const ItemStack& stack, u32 type) {
    if (stack.empty()) return false;
    const item::Patches::Found found = item::effective(stack, type);
    if (found.state != item::Patches::State::kInherit) return found.state == item::Patches::State::kSet;
    return item::default_of(stack.item(), type).has;
}

}  // namespace

// HoneycombItem.getWaxed, and "setBlockAndUpdate" of what it gives: copper takes wax - the waxed block with the properties it
// had. False: it is nothing that takes any. (A hand's honeycomb, and a dispenser's.)
bool Game::wax_block(BlockPos pos, BlockState& waxed) {
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const u32 into = world::waxed_block(world::block_of(old));
    if (!into) return false;
    waxed = static_cast<BlockState>(into + (old - world::block_info_of(old).first_state));
    set_block(pos, waxed);
    return true;
}

// HoneycombItem.useOn. (An advancement hears of it twice, as of whatever transforms a block: here, of the block as it was, and
// from Game::on_use_item_on, of what it is then.)
Game::Used Game::use_honeycomb(u32 pi, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos;
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& was = world::block_info_of(old);
    BlockState waxed;
    if (!world::waxed_block(world::block_of(old))) return Used::kPass;
    Criteria::item_used_on_block(*this, pi, pos, equipment(pi, u.hand == 0 ? item::equip::kMainhand : item::equip::kOffhand));
    if (!wax_block(pos, waxed)) return Used::kPass;
    game_event(events::kBlockChange, pos, pi, waxed);
    // (Its holder's client did both by itself.)
    level_event(kLevelEventWaxOn, pos, 0, pi);
    play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, pi);
    // The other half of a double chest shows it too - and the sound is played again, where it was.
    BlockPos other;
    if (was.kind == block_kind::kChest && chest_other_half(old, pos, other)) {
        game_event(events::kBlockChange, other, pi, world_.block(other.x, other.y, other.z));
        level_event(kLevelEventWaxOn, other, 0, pi);
        play_sound(gen::sound::kItemHoneycombWaxOn, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f,
                   pi);
    }
    return Used::kSuccess;
}

// Item.useOn -> BlockTransformer.transformBlock: the first transform of the stack's transformer
// that has something to make of the block, on a face it allows.
Game::Used Game::transform_block(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const u32 transformer = item::transformer_of(held);
    if (!transformer) return Used::kPass;
    // playerHasBlockingItemUseIntent: with a shield in the other hand the click is the shield's,
    // unless the player sneaks.
    const Player& p = players_[pi];
    if (u.hand == 0 && !p.shift && has_component(p.menu.inv.items[inv::kOffhand], item::component::kBlocksAttacks))
        return Used::kPass;
    return transform_at(transformer, u.pos, u.direction, held, pi, u.hand, nullptr) ? Used::kSuccess : Used::kPass;
}

// ...by nobody's hand (UseOnContext.nonPlayer), of whichever transformer: a dispenser's stack, at the block before it, by the
// face that looks at the dispenser. False: it makes nothing of that block. `stack` is what is left of it.
bool Game::transform_by_nobody(u32 transformer, BlockPos pos, u32 face, ItemStack& stack) {
    const ItemStack held = stack;
    return transform_at(transformer + 1, pos, face, held, kNone, 0, &stack);
}

// The transform itself. `transformer`: its number and one more; `held`: the stack as it was; `pi` (kNone: nobody) has it in
// `hand`, else it is `*theirs`.
bool Game::transform_at(u32 transformer, BlockPos pos, u32 face, const ItemStack& held, u32 pi, u32 hand, ItemStack* theirs) {
    const BlockState old = world_.block(pos.x, pos.y, pos.z);
    const world::BlockInfo& was = world::block_info_of(old);
    Transformed made;
    const auto& packs = library_->transformers;
    if (UNLIKELY(packs != nullptr) ? !transform_by_packs(*packs, transformer - 1, pos, face, made)
                                   : !transform_by_rows(transformer, old, pos, face, made))
        return false;
    BlockState now = made.into;
    if (made.from_neighbors) now = update_from_neighbour_shapes(now, pos);
    if (pi != kNone) Criteria::item_used_on_block(*this, pi, pos, held);  // (of the block as it was)
    // "loot.ifPresent(... Block.dropFromBlockInteractLootTable ...)": what the old block gives the tool, out of
    // its middle or out of the face that was clicked (DropStrategy) - the roots of rooted dirt.
    if (made.loot || made.table) {
        std::vector<ItemStack> drops;
        if (made.table)
            Tables::block(*this, drawn_loot_table(library_.get(), *made.table), old, pos, held, pi, true, nullptr, false, drops);
        else
            block_drops(old, pos, held, true, drops, loot::interact_table(made.loot), nullptr, pi);
        for (ItemStack& stack : drops)
            made.drop_at_face ? pop_resource_from_face(pos, face, std::move(stack)) : pop_resource(pos, std::move(stack));
    }
    // "if (itemInHand.isStackable()) itemInHand.consume(consumeOnUse ? 1 : 0, player); else if (level instanceof ServerLevel)
    // itemInHand.hurtAndBreak(itemDamagePerUse, serverLevel, player, ...)" - ahead of the block.
    if (held.stackable()) {
        if (made.consume) theirs ? theirs->shrink(1) : consume(pi, hand);
    } else if (made.item_damage > 0) {
        theirs ? wear_stack(*theirs, made.item_damage) : hurt_and_break(pi, hand, made.item_damage);
    }
    set_block(pos, now);
    // ("SoundEvent sound = transformData.sound.orElse(null)": of one that says none nothing is heard.)
    play_sound(made.sound, pi, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f, pi);
    if (made.level_event) level_event(made.level_event, pos, 0, pi);
    game_event(events::kBlockChange, pos, pi, now);
    BlockPos other;
    if (made.copper_chest && was.kind == block_kind::kChest && copper_chest(was) && chest_other_half(old, pos, other)) {
        game_event(events::kBlockChange, other, pi, world_.block(other.x, other.y, other.z));
        if (made.level_event) level_event(made.level_event, other, 0, pi);
    }
    return true;
}

// The jar's own four, whose rules are rows. False: it makes nothing of that block.
bool Game::transform_by_rows(u32 transformer, BlockState old, BlockPos pos, u32 face, Transformed& out) const {
    world::BlockTransform its;
    const bool air_above = world::is_air(state_for_client({pos.x, pos.y + 1, pos.z}));  // (BlockState.isAir: the blocks of #air)
    if (!world::block_transform(transformer, world::block_of(old), face, air_above, its)) return false;
    if (!its.into) return false;  // (a block this server cannot simulate: left as it is)
    // CopyPropertiesProvider: the new block withPropertiesOf the old state - or the state a rule names as it is (the hoe's
    // farmland).
    out.into = static_cast<BlockState>(its.exact ? its.into : its.into + (old - world::block_info_of(old).first_state));
    out.sound = item::Sound::of_row(static_cast<u16>(its.sound)), out.level_event = its.level_event, out.loot = its.loot;
    out.from_neighbors = its.from_neighbors, out.copper_chest = its.copper_chest, out.drop_at_face = its.drop_at_face;
    out.consume = its.consumes, out.item_damage = static_cast<i32>(its.item_damage);
    return true;
}

// ...and all there are, where a data pack says something of them: "transformData.blockStateProvider.value().getOptionalState(
// level, level.getRandom(), pos)", of each whose face it is, and the first that has a state.
bool Game::transform_by_packs(const packs::BlockTransformers& all, u32 transformer, BlockPos pos, u32 face, Transformed& out) {
    if (transformer >= all.all.size() || !all.all[transformer]) return false;
    // What all clicks of one tick may ask together: three milliseconds, of the dearest questions there are. (With nothing left a
    // click makes nothing of its block, and its client is told so.)
    constexpr i64 kWorkOfATick = 1 << 16;
    if (transform_tick_ != tick_) transform_tick_ = tick_, transform_left_ = kWorkOfATick;
    Here here(*this);
    here.left = transform_left_;
    const packs::Draws draws = provider_draws();
    bool made = false;
    for (const packs::BlockTransform& t : *all.all[transformer]) {
        if (t.disallowed >> face & 1) continue;
        const i32 into = t.provider.optional_state(here, draws, pos);
        if (here.over || draws.threw) break;
        if (into < 0) continue;
        out.into = static_cast<BlockState>(into);
        out.sound.id = t.sound.number, out.sound.name = t.sound.name;
        out.sound.fixed = t.sound.range.has_value(), out.sound.range = t.sound.range.value_or(0.0f);
        out.level_event = t.level_event, out.table = t.loot.empty() ? nullptr : &t.loot;
        out.from_neighbors = t.from_neighbors, out.copper_chest = t.copper_chest, out.drop_at_face = t.at_face;
        out.consume = t.consume, out.item_damage = t.item_damage;
        made = true;
        break;
    }
    transform_left_ = here.left;
    return made;
}

// The level's source, for what a data pack draws by a provider of its own.
packs::Draws Game::provider_draws() {
    return {this, [](void* g, i32 bound) { return static_cast<i32>(static_cast<Game*>(g)->random_int(static_cast<u32>(bound))); },
            &Game::random_float_of,
            [](void* g) {
                struct {
                    Game& game;
                    double next_double() { return game.random_double(); }
                } source{*static_cast<Game*>(g)};
                return worldgen::Gaussian{}.draw(source);
            }};
}

}  // namespace server
