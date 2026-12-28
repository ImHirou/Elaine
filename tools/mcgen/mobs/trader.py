# SPDX-License-Identifier: GPL-3.0-or-later
"""The wandering trader (server/mobs/mob_wandering_trader.cpp), the goals of whoever trades that no brain has, what brings the
trader (server/mobs/spawner_trader.cpp) - and the one goal of its llamas that is about it."""
WANDERING = "net.minecraft.world.entity.npc.wanderingtrader."
EQUINE = "net.minecraft.world.entity.animal.equine."

FLEES = [("Zombie", 8.0), ("Evoker", 12.0), ("Vindicator", 8.0), ("Vex", 8.0), ("Pillager", 15.0), ("Illusioner", 12.0), ("Zoglin", 10.0)]

CLASSES = {
    "WanderingTrader": {
        "class": WANDERING + "WanderingTrader",
        "hooks": True,
        "ambient": "entity.wandering_trader.ambient",
        "ambient_lines": ["if (!this.isTrading()) goto L11;", "return SoundEvents.WANDERING_TRADER_TRADE;"],
        # (No size of its own for a young one - and no way to be one: no egg makes any, and a tag's age below nought is none.)
        "stays": True, "baby": ("half",),
        "saves": ["DespawnDelay", "wander_target"],
        "goals": [
            ("goal", 0, "FloatGoal", "", {}),
            # `drinks`: 0 the potion, 1 the milk
            ("goal", 0, "UseItemGoal", "PotionContents.createItemStack(Items.POTION, Potions.INVISIBILITY), "
             "SoundEvents.WANDERING_TRADER_DISAPPEARED, &WanderingTrader.lambda$registerGoals$0[this]", {"drinks": 0}),
            ("goal", 0, "UseItemGoal", "new ItemStack(Items.MILK_BUCKET), SoundEvents.WANDERING_TRADER_REAPPEARED, "
             "&WanderingTrader.lambda$registerGoals$1[this]", {"drinks": 1}),
            ("goal", 1, "TradeWithPlayerGoal", "", {}),
            *[("goal", 1, "AvoidEntityGoal", f"{cls}.class, {far}f, 0.5d, 0.5d", {"avoid": cls, "distance": far, "walk": 0.5, "sprint": 0.5})
              for cls, far in FLEES],
            ("goal", 1, "PanicGoal", "0.5d", {"speed": 0.5}),
            ("goal", 1, "LookAtTradingPlayerGoal", "", {"distance": 8.0}),
            ("goal", 2, "WanderingTrader$WanderToPositionGoal", "this, 2.0d, 0.35d", {"stop": 2.0, "speed": 0.35}),
            ("goal", 4, "MoveTowardsRestrictionGoal", "0.35d", {"speed": 0.35}),
            ("goal", 8, "WaterAvoidingRandomStrollGoal", "0.35d", {"speed": 0.35}),
            ("goal", 9, "InteractGoal", "Player.class, 3.0f, 1", {"distance": 3.0, "probability": 1.0}),
            ("goal", 10, "LookAtPlayerGoal", "Mob.class, 8.0f", {"distance": 8.0, "of": "Mob"}),
        ],
        "lambdas": {
            "lambda$registerGoals$0": ["if (!this.level().isDarkOutside()) goto L21;", "if (e.isInvisible()) goto L21;", "goto L22;  // carrying 1"],
            "lambda$registerGoals$1": ["if (!this.level().isBrightOutside()) goto L21;", "if (!e.isInvisible()) goto L21;", "goto L22;  // carrying 1"],
        },
        "declares": {
            "registerGoals": "ported", "getBreedOffspring": "engine", "showProgressBar": "ported", "mobInteract": "ported",
            "updateTrades": "ported", "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "removeWhenFarAway": "engine", "rewardTradeXp": "ported", "getAmbientSound": "ported", "getHurtSound": "elsewhere",
            "getDeathSound": "elsewhere", "getConsumeSoundOverride": "ported", "getTradeUpdatedSound": "ported", "getNotifyTradeSound": "client",
            "setDespawnDelay": "ported", "getDespawnDelay": "ported", "aiStep": "ported", "maybeDespawn": "ported",
            "setWanderTarget": "ported", "getWanderTarget": "ported",
        },
    },
}

GOALS = {
    # A mob that takes something into its hand and uses it up, whatever it holds besides.
    "UseItemGoal": {"flags": "", "declares": {"canUse", "canContinueToUse", "start", "stop"}, "fields": {"drinks": "n"},
                    "digest": {"UseItemGoal": "c287945d606d"}},
    # Who trades stands still, and what ends this ends the trade; and looks at whom it trades with.
    "TradeWithPlayerGoal": {"flags": "MOVE JUMP", "declares": {"canUse", "start", "stop"}, "digest": {"TradeWithPlayerGoal": "880fad8dfd87"}},
    "LookAtTradingPlayerGoal": {"flags": "LOOK", "as": "LookAtPlayerGoal",
                                "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                                "digest": {"LookAtTradingPlayerGoal": "57e0b0848e0a", "LookAtPlayerGoal": "fd29dbfca3d7"}},
    # A LookAtPlayerGoal that stands still for it.
    "InteractGoal": {"flags": "MOVE LOOK", "as": "LookAtPlayerGoal",
                     "declares": {"canUse", "canContinueToUse", "start", "stop", "tick"},
                     "digest": {"InteractGoal": "ce390c537c51", "LookAtPlayerGoal": "fd29dbfca3d7"}},
    "WanderingTrader$WanderToPositionGoal": {"flags": "MOVE", "declares": {"canUse", "stop", "tick"}, "fields": {"stop": "f0", "speed": "speed"},
                                             "digest": {WANDERING + "WanderingTrader$WanderToPositionGoal": "5040b8d6e364"}},
    # (server/mobs/mob_llama.cpp) Who hurt the trader that leads it is its target, once for each hit.
    "TraderLlama$TraderLlamaDefendWanderingTraderGoal": {
        "flags": "TARGET", "declares": {"canUse", "canContinueToUse", "start", "stop"},
        "digest": {EQUINE + "TraderLlama$TraderLlamaDefendWanderingTraderGoal": "933485f028e1", "target.TargetGoal": "49958e882dbb"}},
}

HELD = {
    WANDERING + "WanderingTrader": "868610c5d76f",
    WANDERING + "WanderingTraderSpawner": "ecc3e98ebaad",
    "net.minecraft.world.level.saveddata.WanderingTraderData": "891e4463563e",
    EQUINE + "TraderLlama": "a6664f02bf84",
}


def emit(j) -> str:
    invisibility = j.static_regs["minecraft:potion"]["entries"]["minecraft:invisibility"]["protocol_id"]
    return f"inline constexpr unsigned kInvisibilityPotion = {invisibility};  // Potions.INVISIBILITY\n" + j.set("kNoneIn", "biome", "without_wandering_trader_spawns", "#without_wandering_trader_spawns: the biomes no trader comes to")
