// SPDX-License-Identifier: GPL-3.0-or-later
// The vault: it wakes for the players who come near and have not been rewarded by it yet, shows an item of its loot
// table turning, and takes a key - its trial key, or an ominous one - for a reward that it throws out an item at a
// time. Whom it rewarded it remembers, and rewards no more.
//
// From the 26.3 jar, each function names the method it follows: VaultBlock (getStateForPlacement, useItemOn,
// getTicker), VaultBlockEntity (saveAdditional, loadAdditional, getUpdateTag), VaultBlockEntity.Server (tick,
// tryInsertKey, setVaultState, cycleDisplayItemFromLootTable, getRandomDisplayItemFromLootTable, unlock,
// resolveItemsToEject, canEjectReward, isValidToInsert, shouldCycleDisplayItem, playInsertFailSound), VaultState
// (tickAndGetNext, updateStateForConnectedPlayers, onTransition and the onEnter / onExit of each state,
// ejectResultItem), VaultConfig, VaultServerData, VaultSharedData (their codecs, updateConnectedPlayersWithinRange),
// PlayerDetector.INCLUDING_CREATIVE_PLAYERS, DefaultDispenseItemBehavior.spawnItem.
//
// What it is lives in a Vault beside its Gadget; its Gadget's kept tag is what it saves - config, shared_data,
// server_data and its components - written anew whenever it changes (setChanged), and read into the Vault where it
// was given from outside (a chunk read, a command, a vanilla world): Vault::parsed. What its clients are shown is its
// shared data (getUpdateTag), sent again whenever that changes.
//
// What is NOT here: the particles and sounds its client makes of its own (VaultBlockEntity.Client); the statistic
// of a key used; the advancement.
#include "base/each_once.hpp"
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace vault_props = proto::gen::props::vault;

namespace {

enum : u32 { kInactive, kActive, kUnlocking, kEjecting };                             // VaultState, as the states have it
constexpr i64 kUnlockingDelay = 14;                                                   // UNLOCKING_DELAY_TICKS
constexpr i64 kInsertFailBuffer = 15;                                                 // INSERT_FAIL_SOUND_BUFFER_TICKS
constexpr u32 kMaxRewarded = 128;                                                     // VaultServerData.MAX_REWARD_PLAYERS
constexpr u32 kEventActivate = 3015, kEventDeactivate = 3016, kEventEject = 3017;     // LevelEvent: ANIMATION_VAULT_*
constexpr std::string_view kDefaultTable = "minecraft:chests/trial_chambers/reward";  // BuiltInLootTables.TRIAL_CHAMBERS_REWARD

u32 vault_state(BlockState s) { return (s - world::block_info_of(s).first_state) / vault_props::kVault_stateStride % 4; }
bool ominous(BlockState s) { return (s - world::block_info_of(s).first_state) / vault_props::kOminousStride % 2 == 0; }
BlockState with_vault_state(BlockState s, u32 v) {
    return static_cast<BlockState>(s - vault_state(s) * vault_props::kVault_stateStride + v * vault_props::kVault_stateStride);
}

void put_uuid(nbt::Writer& w, const Uuid& u) {  // UUIDUtil.CODEC: four ints, the most significant first (a list's element)
    w.put_int(4);
    for (const i32 part :
         {static_cast<i32>(u.hi >> 32), static_cast<i32>(u.hi), static_cast<i32>(u.lo >> 32), static_cast<i32>(u.lo)})
        w.put_int(part);
}
bool read_uuid(nbt::Tag t, Uuid& out) {
    if (!t.collection() || t.size() != 4) return false;
    u32 parts[4], i = 0;
    for (const nbt::Tag e : t.elements()) {
        if (!e.numeric()) return false;
        parts[i++] = static_cast<u32>(e.as_int());
    }
    out.hi = static_cast<u64>(parts[0]) << 32 | parts[1];
    out.lo = static_cast<u64>(parts[2]) << 32 | parts[3];
    return true;
}
// UUIDUtil.CODEC_LINKED_SET, lenient: what is no list of UUIDs is the default (none).
bool read_uuids(nbt::Tag t, std::vector<Uuid>& out) {
    out.clear();
    if (!t) return true;
    if (!t.collection()) return false;
    for (const nbt::Tag e : t.elements()) {
        Uuid u;
        if (!read_uuid(e, u)) return out.clear(), false;
        out.push_back(u);
    }
    base::each_once(out, [](const Uuid& a, const Uuid& b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; });
    return true;
}
void put_uuids(nbt::Writer& w, std::string_view name, const std::vector<Uuid>& uuids) {
    w.begin_list(name, nbt::kIntArray, static_cast<u32>(uuids.size()));
    for (const Uuid& u : uuids) put_uuid(w, u);
}
double double_or(nbt::Tag in, std::string_view key, double fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_double() : fallback;
}
// A loot table's key (LootTable.KEY_CODEC): the canonical name of an identifier, or "" for what is none.
std::string table_key(nbt::Tag t) {
    Identifier id;
    if (t.type != nbt::kString || !parse_identifier(t.str(), id)) return {};
    return std::string(id.ns) + ":" + std::string(id.path);
}
bool same_stack(const ItemStack& a, const ItemStack& b) {  // ItemStack.matches
    return a.empty() ? b.empty() : !b.empty() && a.count() == b.count() && item::same_item_same_components(a, b);
}

}  // namespace

Vault* Game::vault_of(u32 gadget) {
    for (Vault& v : vaults_)
        if (v.gadget == gadget) return &v;
    return nullptr;
}

// The VaultBlockEntity constructor: VaultConfig.DEFAULT - the reward table, a trial key - and no data yet.
void Game::new_vault(u32 gadget) {
    Vault v;
    v.gadget = gadget;
    v.key = ItemStack(gen::item::kTrialKey, 1);
    v.loot_table = std::string(kDefaultTable);
    vaults_.push_back(std::move(v));
}

void Game::vault_freed(u32 gadget) {
    for (Vault& v : vaults_)
        if (v.gadget == gadget) v.gadget = kNone;  // (tick_vaults takes the entry out)
}

// ---------------------------------------------------------------------------- what it keeps

// saveAdditional: config, shared_data, server_data - each a record whose fields that are their defaults are left out.
void Game::write_vault(const Vault& v, nbt::Writer& w, bool shared_only) const {
    if (!shared_only) {
        w.begin_compound("config");
        if (v.loot_table != kDefaultTable) w.put_string("loot_table", v.loot_table);
        if (v.activation_range != 4.0) w.put_double("activation_range", v.activation_range);
        if (v.deactivation_range != 4.5) w.put_double("deactivation_range", v.deactivation_range);
        if (!v.key.empty()) {
            w.begin_compound("key_item");
            item::stack_to_nbt(v.key, w);
            w.end_compound();
        }
        if (!v.display_table.empty()) w.put_string("override_loot_table_to_display", v.display_table);
        w.end_compound();
    }
    w.begin_compound("shared_data");
    if (!v.display.empty()) {
        w.begin_compound("display_item");
        item::stack_to_nbt(v.display, w);
        w.end_compound();
    }
    if (!v.connected.empty()) put_uuids(w, "connected_players", v.connected);
    if (v.particles_range != 4.5) w.put_double("connected_particles_range", v.particles_range);
    w.end_compound();
    if (shared_only) return;
    w.begin_compound("server_data");
    if (!v.rewarded.empty()) put_uuids(w, "rewarded_players", v.rewarded);
    if (v.resumes_at != 0) w.put_long("state_updating_resumes_at", v.resumes_at);
    if (!v.to_eject.empty()) {
        w.begin_list("items_to_eject", nbt::kCompound, static_cast<u32>(v.to_eject.size()));
        for (const ItemStack& s : v.to_eject) {
            item::stack_to_nbt(s, w);
            w.end_compound();
        }
    }
    if (v.total_ejections != 0) w.put_int("total_ejections_needed", v.total_ejections);
    w.end_compound();
}

// loadAdditional: server_data (VaultServerData.set: what it says of when it wakes, what it has to throw out and whom
// it rewarded - not how many it was to throw out), config (or VaultConfig.DEFAULT), shared_data - each read as its
// codec reads it: a field that is wrong is its default (lenientOptionalFieldOf); a config whose ranges are the
// wrong way round is none. False: a stack in it holds what this server does not read.
bool Game::read_vault(nbt::Tag in, Vault& v) {
    bool ok = true;
    const auto stack = [&](nbt::Tag t, ItemStack& out) {
        out = {};
        if (t.type != nbt::kCompound) return;
        ItemStack s;
        const item::Verdict verdict = item::stack_from_nbt(t, s);
        if (verdict == item::Verdict::kUnsupported) ok = false;
        if (verdict == item::Verdict::kOk) out = std::move(s);
    };
    if (const nbt::Tag server = in.get("server_data"); server.type == nbt::kCompound) {
        if (!read_uuids(server.get("rewarded_players"), v.rewarded)) v.rewarded.clear();
        if (const nbt::Tag t = server.get("state_updating_resumes_at"); t.numeric())
            v.resumes_at = t.as_long();
        else
            v.resumes_at = 0;
        v.to_eject.clear();
        if (const nbt::Tag items = server.get("items_to_eject"); items.type == nbt::kList) {
            for (const nbt::Tag e : items.elements()) {
                ItemStack s;
                stack(e, s);
                if (s.empty()) {  // (one bad element and the list is none)
                    v.to_eject.clear();
                    break;
                }
                v.to_eject.push_back(std::move(s));
            }
        }
    }
    v.loot_table = std::string(kDefaultTable);
    v.activation_range = 4.0, v.deactivation_range = 4.5;
    v.key = ItemStack(gen::item::kTrialKey, 1);
    v.display_table.clear();
    if (const nbt::Tag config = in.get("config"); config.type == nbt::kCompound) {
        std::string table = table_key(config.get("loot_table"));
        const double activation = double_or(config, "activation_range", 4.0),
                     deactivation = double_or(config, "deactivation_range", 4.5);
        ItemStack key;
        stack(config.get("key_item"), key);
        if (activation <= deactivation) {  // (VaultConfig.validate)
            v.loot_table = table.empty() ? std::string(kDefaultTable) : std::move(table);
            v.activation_range = activation, v.deactivation_range = deactivation;
            v.key = std::move(key);
            v.display_table = table_key(config.get("override_loot_table_to_display"));
        }
    }
    if (const nbt::Tag shared = in.get("shared_data"); shared.type == nbt::kCompound) {
        stack(shared.get("display_item"), v.display);
        if (!read_uuids(shared.get("connected_players"), v.connected)) v.connected.clear();
        v.particles_range = double_or(shared, "connected_particles_range", 4.5);
    }
    return ok;
}

// BlockEntity.setChanged: what it is is written into its kept tag (beside its components) - which a chunk saves.
void Game::store_vault(const Vault& v) {
    Gadget& g = gadgets_[v.gadget];
    nbt::Doc doc;
    const nbt::Tag components = kept_entry(g.keep, "components", doc);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_vault(v, w, false);
    if (components) w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
    drop_kept(g.keep);
    g.keep = keep_tag({tag.data, tag.len});
    world_.mark_dirty(g.x, g.z);
}

// VaultBlockEntity.getUpdateTag: its shared data alone. (A kept tag that came from outside is read first.)
void Game::show_vault(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Vault* v = vault_of(ref->data);
    if (!v) return;
    if (!v->parsed) {
        v->parsed = true;
        nbt::Doc doc;
        if (gadgets_[ref->data].keep != kNone &&
            doc.parse(opaque_[gadgets_[ref->data].keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            read_vault(doc.root(), *v);
    }
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_vault(*v, w, true);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// ---------------------------------------------------------------------------- what it does

// LootTable.getRandomItems of a table of containers: of the world's sequence of the table (getRandomItems(params):
// what a reward is), or of the level's source (what it shows) - each stack no larger than its item stacks.
void Game::roll_table(std::string_view name, bool sequence, BlockPos pos, std::vector<ItemStack>& out) {
    out.clear();
    const i32 table = loot::chest_table(name);
    if (table < 0) return;
    static const ItemStack kNoTool;
    // (MinecraftServer.getRandomSequence: the server's - server/shared.hpp - held until the table has run.)
    std::optional<Shared::Held> held;
    if (sequence) held.emplace(shared_);
    RandomSequence* kept = sequence ? &held->sequence(name) : nullptr;
    struct Run {
        Game* game;
        worldgen::XoroshiroRandom sequence;
        bool by_sequence;
    } run{this, worldgen::XoroshiroRandom(kept ? kept->lo : 1, kept ? kept->hi : 1), kept != nullptr};
    loot::Context ctx{world::kAir,
                      &kNoTool,
                      true,
                      &run,
                      [](void*, i32) { return world::kAir; },
                      [](void* user) {
                          Run& r = *static_cast<Run*>(user);
                          return r.by_sequence ? r.sequence.next_float() : r.game->random_float();
                      },
                      [](void* user, u32 bound) {
                          Run& r = *static_cast<Run*>(user);
                          return r.by_sequence ? static_cast<u32>(r.sequence.next_int(static_cast<i32>(bound)))
                                               : r.game->random_int(bound);
                      }};
    ctx.next_bool = [](void* user) {
        Run& r = *static_cast<Run*>(user);
        return r.by_sequence ? r.sequence.next_boolean() : r.game->random_int(2) != 0;
    };
    ctx.biome = biome_at(pos.x, pos.y, pos.z);
    loot::Drop made[loot::kMaxDrops];
    const u32 n = loot::table_loot(ctx, loot::chest_table_row(static_cast<u32>(table)), made);
    for (u32 i = 0; i < n; ++i) {  // createStackSplitter
        if (made[i].item == 0 || made[i].count <= 0) continue;
        const ItemStack stack = loot::stack_of(made[i]);
        for (u32 left = static_cast<u32>(made[i].count); left > 0;) {
            const u32 take = std::min(left, stack.max_stack());
            out.push_back(stack.with_count(take));
            left -= take;
        }
    }
    if (kept) kept->lo = run.sequence.lo, kept->hi = run.sequence.hi;
}

// VaultSharedData.setDisplayItem: a new one is shown.
void Game::vault_display(Vault& v, const ItemStack& stack) {
    if (same_stack(v.display, stack)) return;
    v.display = stack;
    v.shared_dirty = true;
}

// cycleDisplayItemFromLootTable: one that cannot reward shows nothing; else an item of its table - or of the table
// it shows - drawn from the level's source.
void Game::vault_cycle(Vault& v, u32 state, BlockPos pos) {
    if (v.key.empty() || state == kInactive) return vault_display(v, {});  // canEjectReward
    std::vector<ItemStack> made;
    roll_table(v.display_table.empty() ? v.loot_table : v.display_table, false, pos, made);
    vault_display(v, made.empty() ? ItemStack() : made[random_int(static_cast<u32>(made.size()))]);  // Util.getRandom
}

// VaultSharedData.updateConnectedPlayersWithinRange: the players within `range` of it - by the block they stand in, a
// spectator none of them, a creative one too - that it has not rewarded.
void Game::vault_connected(Vault& v, BlockPos pos, double range) {
    std::vector<Uuid> now;
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi) {
        if (players_[pi].spectator()) continue;
        const i64 dx = proto::floor_int(ents_.x[pi]) - pos.x, dy = proto::floor_int(ents_.y[pi]) - pos.y,
                  dz = proto::floor_int(ents_.z[pi]) - pos.z;
        if (static_cast<double>(dx * dx + dy * dy + dz * dz) >= range * range) continue;  // Vec3i.closerThan
        const Uuid& u = players_[pi].uuid;
        if (std::find(v.rewarded.begin(), v.rewarded.end(), u) == v.rewarded.end()) now.push_back(u);
    }
    const auto same = [&] {
        if (now.size() != v.connected.size()) return false;
        for (const Uuid& u : now)
            if (std::find(v.connected.begin(), v.connected.end(), u) == v.connected.end()) return false;
        return true;
    };
    if (same()) return;
    v.connected = std::move(now);
    v.shared_dirty = true;
}

// VaultState.updateStateForConnectedPlayers: whoever is near now; it looks again in twenty ticks.
u32 Game::vault_by_players(Vault& v, BlockPos pos, double range) {
    vault_connected(v, pos, range);
    v.resumes_at = static_cast<i64>(time_) + 20;
    v.server_dirty = true;
    return v.connected.empty() ? kInactive : kActive;
}

// setVaultState: its block takes the state, then what leaving the old one and entering the new one do.
void Game::vault_set_state(u32 gadget, BlockPos pos, BlockState from, BlockState to) {
    set_block(pos, to);
    Vault* v = vault_of(gadget);
    if (!v) return;
    const u32 was = vault_state(from), now = vault_state(to);
    const double x = pos.x + 0.5, y = pos.y + 0.5, z = pos.z + 0.5;
    if (was == kEjecting)  // EJECTING.onExit
        play_sound(gen::sound::kBlockVaultCloseShutter, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f);
    switch (now) {
        case kInactive:
            vault_display(*v, {});
            level_event(kEventDeactivate, pos, ominous(to) ? 1 : 0);
            break;
        case kActive:
            if (v->display.empty()) vault_cycle(*v, now, pos);
            level_event(kEventActivate, pos, ominous(to) ? 1 : 0);
            break;
        case kUnlocking: play_sound(gen::sound::kBlockVaultInsertItem, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f); break;
        default: play_sound(gen::sound::kBlockVaultOpenShutter, cb::Sound::kSourceBlocks, x, y, z, 1.0f, 1.0f); break;
    }
}

// VaultState.ejectResultItem: a stack out of its top (DefaultDispenseItemBehavior.spawnItem, upwards at a speed of
// two), seen and heard - the higher the further through the reward it is.
void Game::vault_eject(BlockPos pos, ItemStack stack, float progress) {
    const double x = pos.x + 0.5, y = pos.y + 1.2 - 0.125, z = pos.z + 0.5;
    const double pow = random_double() * 0.1 + 0.2;
    (void)pow;  // (up: no step along x or z for it to scale)
    const auto triangle = [&](double mode) { return mode + 0.0172275 * 2.0 * (random_double() - random_double()); };
    const double vx = triangle(0.0), vy = triangle(0.2), vz = triangle(0.0);
    spawn_item(std::move(stack), x, y, z, vx, vy, vz, 0, 0);  // (no setDefaultPickUpDelay, as out of a dispenser)
    level_event(kEventEject, pos, 0);
    play_sound(gen::sound::kBlockVaultEjectItem, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
               0.8f + 0.4f * progress);
}

// VaultState.tickAndGetNext
u32 Game::vault_next(Vault& v, u32 state, BlockPos pos) {
    switch (state) {
        case kInactive: return vault_by_players(v, pos, v.activation_range);
        case kActive: return vault_by_players(v, pos, v.deactivation_range);
        case kUnlocking:
            v.resumes_at = static_cast<i64>(time_) + 20;
            v.server_dirty = true;
            return kEjecting;
        default: {
            if (v.to_eject.empty()) {  // markEjectionFinished
                v.total_ejections = 0;
                v.server_dirty = true;
                return vault_by_players(v, pos, v.deactivation_range);
            }
            // ejectionProgress: of how many there were to throw out, how far through it is
            const float progress = v.total_ejections == 1 ? 1.0f
                                                          : 1.0f - (static_cast<float>(v.to_eject.size()) - 1.0f) /
                                                                       (static_cast<float>(v.total_ejections) - 1.0f);
            ItemStack next = std::move(v.to_eject.back());
            v.to_eject.pop_back();
            v.server_dirty = true;
            const u32 gadget = v.gadget;
            vault_eject(pos, std::move(next), progress);
            Vault* now = vault_of(gadget);  // (an item made: entities moved, nothing of the vaults)
            if (!now) return kEjecting;
            vault_display(*now, now->to_eject.empty() ? ItemStack() : now->to_eject.back());
            now->resumes_at = static_cast<i64>(time_) + 20;
            return kEjecting;
        }
    }
}

// VaultBlockEntity.Server.tick for every vault, where vanilla ticks block entities: after the entities.
void Game::tick_vaults() {
    const i64 now = static_cast<i64>(time_);
    for (usize i = 0; i < vaults_.size(); ++i) {
        if (vaults_[i].gadget == kNone) {
            vaults_[i] = std::move(vaults_.back());
            vaults_.pop_back();
            --i;
            continue;
        }
        const u32 gadget = vaults_[i].gadget;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;  // Level.shouldTickBlocksAt
        const BlockState state = world_.block(pos.x, pos.y, pos.z);
        if (world::block_info_of(state).kind != block_kind::kVault) continue;
        if (!vaults_[i].parsed) show_vault(pos);
        Vault& v = vaults_[i];
        const u32 current = vault_state(state);
        if (now % 20 == 0 && current == kActive) vault_cycle(v, current, pos);  // shouldCycleDisplayItem
        BlockState next = state;
        if (now >= v.resumes_at) {
            next = with_vault_state(state, vault_next(v, current, pos));
            if (next != state) vault_set_state(gadget, pos, state, next);
        }
        Vault* after = vault_of(gadget);
        if (!after || (!after->server_dirty && !after->shared_dirty)) continue;
        store_vault(*after);        // (setChanged)
        if (after->shared_dirty) {  // ("sendBlockUpdated(pos, state, next, 2)": its clients are shown its shared data)
            show_vault(pos);
            world_.block_changed(pos.x, pos.y, pos.z);
        }
        after->server_dirty = after->shared_dirty = false;
    }
}

// VaultBlock.useItemOn -> VaultBlockEntity.Server.tryInsertKey: of an awake vault, the key - one that is not its key
// is refused, and one of a player it rewarded already - is taken for what its table gives that player, which it
// throws out an item at a time; it remembers whom it rewarded.
Game::Used Game::use_vault(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    if (held.empty() || vault_state(state) != kActive) return Used::kPass;  // TRY_WITH_EMPTY_HAND: no useWithoutItem
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !vault_of(ref->data)) return Used::kPass;
    const u32 gadget = ref->data;
    Vault& v = *vault_of(gadget);
    const auto fail = [&](u32 sound) {  // playInsertFailSound: no oftener than every fifteen ticks
        if (static_cast<i64>(time_) < v.last_fail + kInsertFailBuffer) return;
        play_sound(sound, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
        v.last_fail = static_cast<i64>(time_);
    };
    const Uuid who = players_[pi].uuid;
    if (v.key.empty()) return Used::kSuccessServer;  // canEjectReward
    if (!item::same_item_same_components(held, v.key) || held.count() < v.key.count()) {
        fail(gen::sound::kBlockVaultInsertItemFail);
        return Used::kSuccessServer;
    }
    if (std::find(v.rewarded.begin(), v.rewarded.end(), who) != v.rewarded.end()) {
        fail(gen::sound::kBlockVaultRejectRewardedPlayer);
        return Used::kSuccessServer;
    }
    std::vector<ItemStack> items;
    roll_table(v.loot_table, true, pos, items);  // resolveItemsToEject
    if (items.empty()) return Used::kSuccessServer;
    const u32 key_count = v.key.count();
    if (!players_[pi].instabuild()) {  // ItemStack.consume(keyItem.getCount(), player)
        ItemStack& stack = hand == 0 ? players_[pi].menu.inv.selected_item() : players_[pi].menu.inv.items[inv::kOffhand];
        stack.shrink(key_count);
        if (stack.empty()) stack = {};
        touch_inventory(pi);
    }
    // unlock
    v.total_ejections = static_cast<i32>(items.size());
    v.to_eject = std::move(items);
    vault_display(v, v.to_eject.back());
    v.resumes_at = static_cast<i64>(time_) + kUnlockingDelay;
    v.server_dirty = true;
    vault_set_state(gadget, pos, state, with_vault_state(state, kUnlocking));
    Vault* after = vault_of(gadget);
    if (!after) return Used::kSuccessServer;
    after->rewarded.push_back(who);  // addToRewardedPlayers: the first of them goes past 128
    if (after->rewarded.size() > kMaxRewarded) after->rewarded.erase(after->rewarded.begin());
    after->server_dirty = true;
    vault_connected(*after, pos, after->deactivation_range);
    return Used::kSuccessServer;
}

}  // namespace server
