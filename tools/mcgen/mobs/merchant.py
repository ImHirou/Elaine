# SPDX-License-Identifier: GPL-3.0-or-later
"""What a villager and a wandering trader have in common: AbstractVillager (server/mobs/merchants.cpp; docs/conventions/trading.md)."""
NPC = "net.minecraft.world.entity.npc."

CLASSES = {
    "AbstractVillager": {
        "class": NPC + "villager.AbstractVillager",
        "hooks": True,
        "saves": ["Offers", "DueTrades", "Inventory"],
        "declares": {
            # (finalizeSpawn: "groupData = new AgeableMobGroupData(false)" where it has none - no herd's young one is drawn:
            # Game::finalize_shared, SpawnGroup::baby_chance.)
            "finalizeSpawn": "ported", "getUnhappyCounter": "ported", "setUnhappyCounter": "ported", "getVillagerXp": "ported",
            "defineSynchedData": "ported", "setTradingPlayer": "ported", "getTradingPlayer": "ported", "isTrading": "ported",
            "getOffers": "ported", "overrideOffers": "client", "overrideXp": "client", "notifyTrade": "ported",
            "rewardTradeXp": "ported", "showProgressBar": "ported", "notifyTradeUpdated": "ported",
            "getNotifyTradeSound": "client", "getTradeUpdatedSound": "ported", "playCelebrateSound": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported", "teleport": "ported", "stopTrading": "ported",
            "die": "ported", "addParticlesAroundSelf": "client", "canBeLeashed": "elsewhere", "canShearEquipment": "ported",
            "getInventory": "ported",
            "getSlot": "ported", "updateTrades": "ported", "addOffersFromTradeSet": "ported",
            "addOffersFromItemListings": "ported", "addOffersFromItemListingsWithoutDuplicates": "ported",
            "getRopeHoldPosition": "client", "isClientSide": "client", "stillValid": "ported",
        },
    },
}
