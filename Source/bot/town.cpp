/**
 * @file bot/town.cpp
 *
 * Implementation of the town loop.
 */
#include "bot/town.h"

#include "stores.h"

#include "towners.h"

#include "quests.h"

#include "bot/monsters.h"

#include "bot/nav.h"

#include "bot/move.h"

#include "bot/loot.h"
#include "bot/shops.h"
#include "bot/stash.h"
#include "bot/state.h"
#include "bot/trace.h"

namespace devilution::bot {

TownStop townStop = TownStop::Stash;

/** @brief First errand the current stop still has work for; advances the stop when done. */
void PickTownTask(Player &player, bool identifyPending, bool savingForIdentify)
{
	if (ticks % 300 == 0)
		TraceFmt("bot: pick town task, stop %d, stashDone %d stashable %d junk %d identify %d gold %d", static_cast<int>(townStop), townStashDone ? 1 : 0, HasStashableItem(player) ? 1 : 0, FindJunk(player) >= 0 ? 1 : 0, identifyPending ? 1 : 0, player._pGold);
	for (int guard = 0; guard < 6 && shop.task == ShopTask::None; guard++) {
		switch (townStop) {
		case TownStop::Stash:
			if (!townStashDone && HasStashableItem(player))
				BeginShopTask(ShopTask::Stash);
			else
				townStop = TownStop::Cain;
			break;
		case TownStop::Cain:
			if (identifyPending && !savingForIdentify && !townIdentifyDone)
				BeginShopTask(ShopTask::Identify);
			else if (identifyPending && savingForIdentify && !townSoldOut && FindJunk(player) >= 0)
				townStop = TownStop::Smith;     // earn Cain's fee at the smith, then come back
			else
				townStop = TownStop::Smith;
			break;
		case TownStop::Smith:
			if (!townSoldOut && FindJunk(player) >= 0)
				BeginShopTask(ShopTask::Sell);
			else if (!savingForIdentify && !townRepairDone && HasRepairNeeded(player))
				BeginShopTask(ShopTask::Repair);
			else if (!savingForIdentify && !townUpgradeDone && (IsUnarmed(player) || HasUpgrade(player)))
				BeginShopTask(ShopTask::Upgrade);
			else if (identifyPending && !savingForIdentify && !townIdentifyDone)
				townStop = TownStop::Cain;      // the sale paid for Cain: name the loot now
			else
				townStop = TownStop::Healer;
			break;
		case TownStop::Healer:
			if (!townHealDone && player._pHitPoints * 10 < player._pMaxHP * 7)
				BeginShopTask(ShopTask::Heal);
			else if (!savingForIdentify && !townPotionsDone && CountHealingPotions(player) < 15 && FindSupply(player, true, false) >= 0)
				BeginShopTask(ShopTask::Potions, 15);
			else
				townStop = TownStop::Witch;
			break;
		case TownStop::Witch:
			if (!townSellMiscDone && HasMiscJunk(player))
				BeginShopTask(ShopTask::SellMisc);
			else if (!savingForIdentify && !townPotionsDone && CountPortalScrolls(player) < PortalScrollsWanted && FindSupply(player, false, true) >= 0)
				BeginShopTask(ShopTask::Potions, 0, true);
			else
				townStop = TownStop::None;
			break;
		case TownStop::None:
			break;
		}
	}
}

/**
 * @brief Hand a quest item to the towner who asks for it.
 *
 * The dialog is opened like a counter; the option is located by reading the menu lines, since
 * every towner keeps his quest line at a different index. One keystroke per few ticks keeps the
 * dialog scrolling like a human's.
 */




} // namespace devilution::bot
