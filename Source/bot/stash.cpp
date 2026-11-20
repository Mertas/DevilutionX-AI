/**
 * @file bot/stash.cpp
 *
 * Implementation of the stash errands.
 */
#include "bot/stash.h"

#include <algorithm>
#include <cstdio>

#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "inv.h"
#include "itemdat.h"
#include "qol/stash.h"

namespace devilution::bot {

/** @brief True when the pack carries an unreadable book or a unique that belongs in the stash. */
bool HasStashableItem(const Player &player)
{
	// Gold alone earns the walk only when there is a real surplus to bank: with a purse barely
	// over the reserve the hero walked to Gillian to deposit nothing, which the player saw as
	// "0 items and 0 gold".
	if (player._pGold > StashGoldReserve + 500)
		return true;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty())
			continue;
		if (item._iMagical == ITEM_QUALITY_UNIQUE)
			return true;
		if (item._iMiscId == IMISC_BOOK && !player.CanUseItem(item))
			return true;
	}
	return false;
}

/**
 * @brief Free one stash cell by taking the cheapest book out of it.
 *
 * Books are the only thing the stash accumulates without limit: a spell the hero cannot read
 * is kept "for later" and later never comes. The book goes back to the pack so the next town
 * trip sells it, and the unique that needed the room goes in.
 */
bool MakeStashRoom(Player &player)
{
	int cheapest = -1;
	for (int i = 0; i < static_cast<int>(Stash.stashList.size()); i++) {
		const Item &item = Stash.stashList[i];
		if (item.isEmpty() || item._iMiscId != IMISC_BOOK)
			continue;
		if (cheapest < 0 || item._iIvalue < Stash.stashList[cheapest]._iIvalue)
			cheapest = i;
	}
	if (cheapest < 0)
		return false;
	Item book = Stash.stashList[cheapest];
	Stash.RemoveStashItem(static_cast<StashStruct::StashCell>(cheapest));
	Stash.dirty = true;
	if (AutoPlaceItemInInventory(player, book))
		gearSaleWanted = true;
	TraceFmt("bot: made stash room by taking out a book (value %d)", book._iIvalue);
	return true;
}

void DepositToStash(Player &player)
{
	int items = 0;
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty())
			continue;
		const bool unique = item._iMagical == ITEM_QUALITY_UNIQUE;
		const bool unreadableBook = item._iMiscId == IMISC_BOOK && !player.CanUseItem(item);
		if (!unique && !unreadableBook)
			continue;
		bool placed = AutoPlaceItemInStash(player, item, true);
		if (!placed && unique && MakeStashRoom(player))
			placed = AutoPlaceItemInStash(player, item, true);
		if (placed) {
			if (unique)
				TraceFmt("bot: unique %s (value %d, identified %d) is in the stash", item._iIName, item._iIvalue, item._iIdentified ? 1 : 0);
			player.RemoveInvItem(i);
			items++;
		}
	}
	int gold = 0;
	for (int i = player._pNumInv - 1; i >= 0 && player._pGold > StashGoldReserve; i--) {
		Item &pile = player.InvList[i];
		if (!pile.isGold())
			continue;
		const int take = std::min(pile._ivalue, player._pGold - StashGoldReserve);
		if (take <= 0)
			break;
		Stash.gold += take;
		player._pGold -= take;
		pile._ivalue -= take;
		gold += take;
		if (pile._ivalue <= 0)
			player.RemoveInvItem(i);
	}
	if (items + gold > 0) {
		player._pGold = CalculateGold(player);
		Stash.dirty = true;
		TraceFmt("bot: stash deposit %d item(s) and %d gold, purse %d, stash gold %d", items, gold, player._pGold, Stash.gold);
		// Panel summary: what the stash stop actually moved, no coordinates.
		char summary[128];
		if (items > 0 && gold > 0)
			std::snprintf(summary, sizeof(summary), "stashed %d item%s and %d gold", items, items == 1 ? "" : "s", gold);
		else if (items > 0)
			std::snprintf(summary, sizeof(summary), "stashed %d item%s", items, items == 1 ? "" : "s");
		else
			std::snprintf(summary, sizeof(summary), "stashed %d gold", gold);
		SetStatusHold(summary, 240);
	} else {
		// Nothing moved: say so instead of leaving the last line standing.
		SetStatusHold("nothing to stash", 180);
	}
}

/**
 * @brief Take gold back out of the stash, so town errands are funded again.
 *
 * The stash deposit is a direct shortcut on Stash.gold (no window), so the withdrawal is the
 * same shortcut: create a gold pile in the pack and take it out of the stash. Without this the
 * bot banked its gold, then could not afford potions, repairs or the next upgrade.
 */
void WithdrawGoldFromStash(Player &player, int amount)
{
	if (Stash.gold <= 0 || amount <= 0)
		return;
	amount = std::min(amount, Stash.gold);
	Item pile {};
	pile._itype = ItemType::Gold;
	pile._ivalue = amount;
	if (!GoldAutoPlace(player, pile)) {
		TraceFmt("bot: the pack cannot take %d gold from the stash", amount);
		return;
	}
	Stash.gold -= amount;
	player._pGold = CalculateGold(player);
	Stash.dirty = true;
	TraceFmt("bot: withdrew %d gold from the stash, purse %d", amount, player._pGold);
}

} // namespace devilution::bot
