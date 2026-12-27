// SPDX-License-Identifier: GPL-3.0-or-later
// What shoots: a bow and a crossbow. Ports of (26.3):
//   ProjectileWeaponItem (getHeldProjectile, draw, useAmmo, shoot, createProjectile), Player.getProjectile,
//   BowItem (releaseUsing, getPowerForTime, shootProjectile; its use is Game::on_use_item's),
//   CrossbowItem (use, onUseTick, releaseUsing, tryLoadProjectiles, performShooting, shootProjectile, createProjectile,
//   getDurabilityUse, getShotPitch, getChargingSounds), and LivingEntity.releaseUsingItem
//
// What a crossbow is loaded with is in its stack (CHARGED_PROJECTILES: item/ammo.hpp), and so is everything about whether it
// is: whoever holds it next shoots it. What comes out of either is a projectile like any other (server/entities/projectiles.cpp):
// Game::add_shot makes it, Game::make_arrow says what the weapon does to it - how many it goes through, whether it burns.
//
// Who shoots is a row: a player, or a mob that has somebody to shoot at (shoot_crossbow's `target`: CrossbowAttackMob.
// performCrossbowAttack - server/mobs/item_use.cpp, where what else is a mob's of it is: what it has to load it with, and when
// it begins and lets go).
#include <algorithm>

#include "item/ammo.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace item_kind = proto::gen::item_kind;
namespace gp = proto::gen::physics;

namespace {

// ProjectileWeaponItem.ARROW_ONLY: "itemStack.is(ItemTags.ARROWS)" - an arrow, one with a potion, a spectral one: the items of
// the kind.
bool is_arrow(const ItemStack& stack) { return !stack.empty() && stack.info().kind == item_kind::kArrow; }

bool is_rocket(const ItemStack& stack) { return !stack.empty() && stack.item() == gen::item::kFireworkRocket; }

u32 slot_of(u32 hand) { return hand == cb::SwingAnimation::kMainHand ? item::equip::kMainhand : item::equip::kOffhand; }

}  // namespace

// Player.getProjectile(weapon): what a hand holds of what it shoots, the off hand first (getSupportedHeldProjectiles: a
// crossbow's are ARROW_OR_FIREWORK), else the first stack of arrows in the inventory (getAllSupportedProjectiles: of both,
// ARROW_ONLY); their inventory index. kCreativeArrow: none, and whoever has everything shoots all the same; kNoArrows.
i32 Game::find_arrows(u32 pi, const ItemStack& weapon) const {
    const Player& p = players_[pi];
    const Inventory& inv = p.menu.inv;
    const bool rockets = weapon.info().kind == item_kind::kCrossbow;
    const auto shoots = [&](const ItemStack& stack) { return is_arrow(stack) || (rockets && is_rocket(stack)); };
    if (shoots(inv.items[inv::kOffhand])) return static_cast<i32>(inv::kOffhand);
    if (shoots(inv.selected_item())) return inv.selected;
    for (u32 i = 0; i < inv::kSize; ++i)
        if (is_arrow(inv.items[i])) return static_cast<i32>(i);
    return p.instabuild() ? kCreativeArrow : kNoArrows;
}

// What find_arrows found.
ItemStack Game::ammo_at(u32 pi, i32 at) const {
    return at == kCreativeArrow ? ItemStack(gen::item::kArrow, 1) : players_[pi].menu.inv.items[at];
}

// EnchantmentHelper.processProjectileCount(level, weapon, shooter, 1): how many `weapon` shoots at once. Of arrows that are heavy
// (item::kHeavyPatchBytes) no more, here, than are together what a player may have copied at once: each is an entity that is kept
// on disk with the whole of its stack. (Sixteen, of the heaviest there may be.)
i32 Game::drawn_at_once(const ItemStack& weapon, const ItemStack& ammo, u32 shooter) {
    const i32 n = Enchants::projectiles(*this, weapon, shooter, 1);
    const u32 heavy = item::heavy_bytes(ammo);
    return LIKELY(!heavy) ? n : static_cast<i32>(std::min<u64>(static_cast<u64>(n), kCopiedAtOnce / heavy));
}

// ProjectileWeaponItem.draw, useAmmo: what the weapon shoots of the stack find_arrows found - one, or with multishot more, of
// which only the first is taken out of the quiver. Returns how many of that stack are used up - which the caller takes: none of
// who has everything, or where the weapon says so (infinity, of a plain arrow). What costs nothing is nobody's to pick up again
// (INTANGIBLE_PROJECTILE).
u32 Game::draw_ammo(u32 pi, const ItemStack& weapon, i32 at, std::vector<ItemStack>& drawn) {
    return draw_ammo(weapon, ammo_at(pi, at), players_[pi].instabuild(), pi, drawn);
}

// ...of whoever draws `ammo`. `free_of_it`: who has everything (hasInfiniteMaterials: no mob).
u32 Game::draw_ammo(const ItemStack& weapon, const ItemStack& ammo, bool free_of_it, u32 shooter, std::vector<ItemStack>& drawn) {
    const i32 n = drawn_at_once(weapon, ammo, shooter);
    u32 used = 0;
    ItemStack free;  // "copy.set(DataComponents.INTANGIBLE_PROJECTILE, Unit.INSTANCE)", made when it is first asked for
    for (i32 i = 0; i < n; ++i) {
        const i32 use = i > 0 || free_of_it ? 0 : Enchants::ammo_use(*this, weapon, ammo, 1, shooter);
        if (use > static_cast<i32>(ammo.count())) continue;
        if (use > 0) {
            used = static_cast<u32>(use);
            drawn.push_back(ammo.with_count(used));  // "projectile.split(ammoToUse)"
        } else {
            // (One that has no room left for that is not shot for nothing: it would be anybody's to pick up.)
            if (free.empty() && (free = item::with_intangible(ammo.with_count(1))).empty()) break;
            drawn.push_back(free);
        }
    }
    return used;
}

// ProjectileWeaponItem.shoot(level, shooter, hand, weapon, projectiles, power, uncertainty, isCrit, targetOverride): one after
// another, as far apart as the weapon says - the first straight ahead, the next to one side and the other of it -, each for a
// use of the weapon (CrossbowItem.getDurabilityUse): one that breaks shoots no more. `target`: whom a mob shoots at.
//
// (The uses are counted here, and the weapon itself is as worn as they leave it once, behind the last: what wears is made anew,
// all of its components, and a crossbow may be loaded with a thousand arrows. Nothing reads it in between.)
void Game::shoot_projectiles(u32 row, u32 hand, std::span<const ItemStack> projectiles, float power, float uncertainty,
                             bool critical, u32 target) {
    const u32 shooter = ents_.slot[row], slot = slot_of(hand);
    const entity::Handle aim = target == kNone ? 0 : ents_.handle(target);
    const bool crossbow = equipment(row, slot).info().kind == item_kind::kCrossbow;
    const float most = Enchants::spread(*this, equipment(row, slot), row, 0.0f);  // maxAngle
    const i32 n = static_cast<i32>(projectiles.size());
    const float step = n == 1 ? 0.0f : 2.0f * most / static_cast<float>(n - 1);
    const float offset = static_cast<float>((n - 1) % 2) * step / 2.0f;
    float direction = 1.0f;
    const ItemStack fired = item::fired_from(equipment(row, slot), projectiles.size());
    const bool wears = equipment(row, slot).damageable() && !(row < players_.size() && players_[row].instabuild());
    const i32 most_worn = item::max_damage(equipment(row, slot)), worn_before = item::damage_value(equipment(row, slot));
    i32 worn = worn_before;
    bool broken = false;
    for (i32 i = 0; i < n && !broken; ++i) {
        const ItemStack& projectile = projectiles[static_cast<usize>(i)];
        if (projectile.empty()) continue;
        if (UNLIKELY(ents_.full())) break;
        const float angle = offset + direction * static_cast<float>((i + 1) / 2) * step;
        direction = -direction;
        row = ents_.by_slot(shooter);  // (making one may move the rows)
        const bool player = row < players_.size();
        // createProjectile: "projectile.getItem() instanceof ArrowItem ? ... : Items.ARROW", its createArrow - a spectral arrow
        // of its own item, and whatever else a crossbow was loaded with is an arrow that is picked up as that.
        const u32 type = projectile.item() == gen::item::kSpectralArrow ? entity_type::kSpectralArrow : entity_type::kArrow;
        const bool rocket = crossbow && is_rocket(projectile);
        u32 made;
        if (!crossbow) {
            // BowItem.shootProjectile: "shootFromRotation(shooter, xRot, yRot + angle, 0.0f, power, uncertainty)". (A player's:
            // what moves by itself has no known movement here, and a skeleton shoots by its goal.)
            DCHECK(player);
            made = shoot_from(type, row, projectile.with_count(1), 0.0f, power, uncertainty, angle);
        } else {
            // CrossbowItem.shootProjectile: the way its holder looks - its head -, turned by the angle about what is up to it; of
            // a mob that is after somebody, at a third of the way up its target and a fifth of the distance higher.
            const double at[3] = {
                ents_.x[row],
                ents_.y[row] + static_cast<double>(size_of(row).eyes) - (rocket ? 0.15000000596046448 : 0.10000000149011612),
                ents_.z[row]};
            float way[3];
            if (const u32 whom = aim ? ents_.resolve(aim) : kNone; whom != kNone) {
                const double xd = ents_.x[whom] - ents_.x[row], zd = ents_.z[whom] - ents_.z[row];
                const double distance = std::sqrt(xd * xd + zd * zd);
                const double third = ents_.y[whom] + static_cast<double>(size_of(whom).height) * 0.3333333333333333;
                const double to[3] = {xd, third - at[1] + distance * 0.20000000298023224, zd};
                phys::crossbow_way_to(to, ents_.pitch[row], ents_.head_yaw[row], angle, way);
            } else {
                phys::crossbow_way(ents_.pitch[row], ents_.head_yaw[row], angle, way);
            }
            const double towards[3] = {static_cast<double>(way[0]), static_cast<double>(way[1]), static_cast<double>(way[2])};
            // createProjectile: "projectile.is(Items.FIREWORK_ROCKET) ? new FireworkRocketEntity(level, projectile, shooter,
            // shooter.getX(), shooter.getEyeY() - 0.15000000596046448, shooter.getZ(), true) : ..."
            made = rocket ? make_rocket(at, projectile, row, true, towards, power, uncertainty)
                          : shoot_towards(type, at, towards, projectile.with_count(1), power, uncertainty, row);
            row = ents_.by_slot(shooter);
            // getShotPitch: the first as it is; the others by a draw, those of one side higher than those of the other.
            const float pitch = i == 0 ? 1.0f : 1.0f / (random_float() * 0.5f + 1.8f) + ((i & 1) == 1 ? 0.63f : 0.43f);
            play_sound(gen::sound::kItemCrossbowShoot, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row],
                       ents_.z[row], 1.0f, pitch);
        }
        if (!rocket) {
            // AbstractArrow's constructor and setOwner: whose it was for nothing it is nobody's to pick up, and a player's is
            // anybody's. The weapon is a copy, as worn as it is by now.
            make_arrow(type, made, worn == worn_before ? fired : item::with_damage(fired, worn),
                       item::intangible(projectile) ? kPickupCreativeOnly
                       : player                     ? kPickupAllowed
                                                    : kPickupDisallowed,
                       critical);
            if (crossbow)
                shots_[made].sound = gen::sound::kItemCrossbowHit;  // createProjectile: "arrow.setSoundEvent(CROSSBOW_HIT)"
        }
        if (!wears) continue;
        // ItemStack.hurtAndBreak(getDurabilityUse(projectile)): three for a rocket, one for an arrow (Game::wear, but for its
        // end)
        const i32 amount = Enchants::wear(*this, fired, rocket ? 3 : 1, row);
        if (amount == 0) continue;
        // applyDamage: "CriteriaTriggers.ITEM_DURABILITY_CHANGED.trigger(player, this, newDamage)", a use at a time
        if (player && UNLIKELY(Criteria::heard(*this, row, trigger::kItemDurabilityChanged)))
            Criteria::item_durability_changed(*this, row, item::with_damage(equipment(row, slot), worn), java_add(worn, amount));
        worn = std::clamp(java_add(worn, amount), 0, most_worn);
        broken = worn >= most_worn;
    }
    if (worn != worn_before || broken) wear_to(ents_.by_slot(shooter), slot, worn);
}

// LivingEntity.releaseUsingItem: the button is let go of - which is what a bow waits for (Item.releaseUsing); a crossbow has a
// tick more of its use for it ("if (useItem.useOnRelease()) updatingUsingItem()"), and may be loaded by that one.
void Game::release_using(u32 pi) {
    Player& p = players_[pi];
    if (p.use.remaining > 0) {
        const Inventory& inv = p.menu.inv;
        const u32 hand = p.use.hand;
        const ItemStack& stack = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
        // "if (!useItem.isEmpty() && ItemStack.isSameItem(itemInUsedHand, useItem))"
        if (!stack.empty() && stack.item() == p.use.item) {
            // ItemStack.releaseUsing: where Item.releaseUsing says yes, what a use leaves behind it.
            const ItemStack before = stack;
            const i32 held_for = kWeaponUse - p.use.remaining;  // "getUseDuration(stack, entity) - remainingTime"
            bool used = false;
            switch (stack.info().kind) {
                case item_kind::kBow: used = release_bow(pi, hand, held_for); break;
                case item_kind::kTrident: used = release_trident(pi, hand, held_for); break;  // (server/entities/tridents.cpp)
                case item_kind::kCrossbow:  // ("getPowerForTime(...) >= 1.0f && isCharged(itemStack)")
                    used = item::charged(stack) && held_for >= Enchants::crossbow_charge_ticks(*this, stack, pi);
                    break;
                case item_kind::kSpyglass:
                    used = true;
                    spyglass_sound(pi, gen::sound::kItemSpyglassStopUsing);  // SpyglassItem.releaseUsing
                    break;
                default: break;
            }
            if (used) after_use(pi, before, hand);
            if (before.info().kind == item_kind::kCrossbow) tick_use(pi);
        }
    }
    stop_using(pi);
}

// BowItem.releaseUsing: drawn for `held_for` ticks, a bow with arrows to shoot shoots one - as hard as it was
// drawn ("pow = time / 20; pow = (pow * pow + pow * 2) / 3", one at most; under a tenth: nothing), critical at
// full draw - is heard, and wears by one. False: it did not shoot.
bool Game::release_bow(u32 pi, u32 hand, i32 held_for) {
    Inventory& inv = players_[pi].menu.inv;
    const ItemStack& weapon = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    const u32 shot_by = weapon.item();  // (the shot may be its last)
    const i32 at = find_arrows(pi, weapon);
    if (at == kNoArrows) return false;
    float pow = static_cast<float>(held_for) / 20.0f;
    pow = (pow * pow + pow * 2.0f) / 3.0f;
    if (pow > 1.0f) pow = 1.0f;
    if (static_cast<double>(pow) < 0.1 || UNLIKELY(ents_.full())) return false;
    // What the shot copies is paid for: the bow, made anew as worn as it leaves it, and what it shoots, once for each. (Its
    // client has taken the arrow out of the quiver already, and is shown it again.)
    const ItemStack ammo = ammo_at(pi, at);
    if (UNLIKELY(!admit_copy(players_[pi], item::patch_bytes(weapon) + static_cast<u64>(item::patch_bytes(ammo)) *
                                                                           static_cast<u64>(drawn_at_once(weapon, ammo, pi)))))
        return owe_menu(pi), false;
    std::vector<ItemStack> drawn;
    if (const u32 used = draw_ammo(pi, weapon, at, drawn)) {
        inv.items[at].shrink(used);
        if (inv.items[at].empty()) inv.items[at] = {};
    }
    shoot_projectiles(pi, hand, drawn, pow * 3.0f, 1.0f, pow == 1.0f, kNone);
    // "level.playSound(null, x, y, z, ARROW_SHOOT, PLAYERS, 1.0f, 1.0f / (random.nextFloat() * 0.4f + 1.2f) + pow * 0.5f)"
    play_sound(gen::sound::kEntityArrowShoot, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f,
               1.0f / (random_float() * 0.4f + 1.2f) + pow * 0.5f);
    award_stat(pi, stat::used(shot_by));
    touch_inventory(pi);
    return true;
}

// ---------------------------------------------------------------------------- a crossbow

// CrossbowItem.use: one that is loaded shoots; one that is not is drawn, by who has something to load it with (FAIL otherwise:
// nothing). CONSUME, both: no arm swings.
void Game::use_crossbow(u32 pi, const ItemStack& held, u32 hand) {
    if (item::charged(held)) {
        if (!may_use(pi, held)) return;  // (it is made anew twice: empty, and as worn as the shot leaves it)
        // getShootingPower: "projectiles.contains(Items.FIREWORK_ROCKET) ? 1.6f : 3.15f"
        shoot_crossbow(pi, hand, item::charged_with(held, gen::item::kFireworkRocket) ? 1.6f : 3.15f, 1.0f, kNone);
        // ServerPlayerGameMode.useItem: of what has a use duration, and is not being used, the whole menu is told anew.
        if (players_[pi].use.remaining <= 0) resend_menu(pi);
        return;
    }
    if (find_arrows(pi, held) == kNoArrows) return;
    crossbow_start_heard_ = crossbow_mid_heard_ = false;
    start_using(pi, hand, kWeaponUse);
}

// CrossbowItem.onUseTick, of whoever has drawn it for `used` ticks: a fifth of the way it is heard, and again at half; drawn in
// full it is loaded, and that is heard too - as its holder is ("entity.getSoundSource()"; the two before it as a player's).
void Game::crossbow_tick(u32 row, u32 hand, i32 used) {
    const ItemStack& stack = equipment(row, slot_of(hand));
    // (Quick charge past its fourth level leaves no time to load at all: 0.0f / 0.0f in the first tick, which is no number and
    // passes none of these, and more than any in the next.)
    const float percent = static_cast<float>(used) / static_cast<float>(Enchants::crossbow_charge_ticks(*this, stack, row));
    if (percent < 0.2f) crossbow_start_heard_ = crossbow_mid_heard_ = false;
    const item::ChargingSounds sounds = Enchants::charging_sounds(*this, stack);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    if (percent >= 0.2f && !crossbow_start_heard_) {
        crossbow_start_heard_ = true;
        if (sounds.start != item::combat::kNoSound) play_sound(sounds.start, cb::Sound::kSourcePlayers, x, y, z, 0.5f, 1.0f);
    }
    if (percent >= 0.5f && !crossbow_mid_heard_) {
        crossbow_mid_heard_ = true;
        if (sounds.mid != item::combat::kNoSound) play_sound(sounds.mid, cb::Sound::kSourcePlayers, x, y, z, 0.5f, 1.0f);
    }
    if (percent >= 1.0f && !item::charged(stack) &&
        (row < players_.size() ? load_crossbow(row, hand) : mob_load_crossbow(row, hand)) && sounds.end != item::combat::kNoSound)
        play_sound(sounds.end, gp::kEntity[ents_.type[row]].sound_source, x, y, z, 1.0f,
                   1.0f / (random_float() * 0.5f + 1.0f) + 0.2f);
}

// CrossbowItem.tryLoadProjectiles: what is drawn goes into the stack. False: there is nothing to load it with - or, here, it
// is more than a stack may hold, or than its holder may copy of late (Game::admit_copy: three arrows are one three times over);
// it is tried again with the next tick, and nothing is used up. So both are asked before any of it is made.
bool Game::load_crossbow(u32 pi, u32 hand) {
    Player& p = players_[pi];
    Inventory& inv = p.menu.inv;
    ItemStack& weapon = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    const i32 at = find_arrows(pi, weapon);
    if (at == kNoArrows) return false;
    const ItemStack ammo = ammo_at(pi, at);
    const u64 loaded = static_cast<u64>(item::patch_bytes(ammo)) * static_cast<u64>(drawn_at_once(weapon, ammo, pi));
    if (UNLIKELY(loaded > item::kMaxPatchBytes) || !admit_copy(p, item::patch_bytes(weapon) + loaded)) return false;
    std::vector<ItemStack> drawn;
    const u32 used = draw_ammo(pi, weapon, at, drawn);
    if (drawn.empty() || !item::load(weapon, drawn)) return false;
    if (used) {
        inv.items[at].shrink(used);
        if (inv.items[at].empty()) inv.items[at] = {};
    }
    touch_inventory(pi);
    return true;
}

// CrossbowItem.performShooting(level, shooter, hand, weapon, power, uncertainty, targetOverride): all it is loaded with, and it
// is empty. A player's arrows are critical ("shooter instanceof Player").
void Game::shoot_crossbow(u32 row, u32 hand, float power, float uncertainty, u32 target) {
    const u32 slot = slot_of(hand);
    ItemStack& weapon = const_cast<ItemStack&>(equipment(row, slot));  // (the game's own, which nothing else holds)
    if (weapon.empty() || !item::charged(weapon)) return;
    std::vector<ItemStack> projectiles;
    item::charged_projectiles(weapon, projectiles);
    item::unload(weapon);
    const bool player = row < players_.size();
    if (player)
        touch_inventory(row);
    else
        worn_pending_.push_back(ents_.handle(row));  // (shown with its next tick, as what wears is: Game::wear)
    const u32 shooter = ents_.slot[row];
    shoot_projectiles(row, hand, projectiles, power, uncertainty, player, target);
    if (!player) return;
    // "if (shooter instanceof ServerPlayer player) { CriteriaTriggers.SHOT_CROSSBOW.trigger(player, weapon);
    // player.awardStat(Stats.ITEM_USED.get(weapon.getItem())); }" - of the weapon as the shot leaves it: one that broke is air.
    row = ents_.by_slot(shooter);
    Criteria::shot_crossbow(*this, row, equipment(row, slot));
    award_stat(row, stat::used(equipment(row, slot).item()));
}

}  // namespace server
