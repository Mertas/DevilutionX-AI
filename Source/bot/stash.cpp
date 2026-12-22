/**
 * @file bot/stash.cpp
 *
 * Implementation of the stash errands.
 */
#include "bot/stash.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "bot/loot.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"
#include "inv.h"
#include "itemdat.h"
#include "qol/stash.h"

namespace devilution::bot {

/**
 * @brief True when the piece beats the worn item of its slot while that slot holds a unique.
 *
 * The upgrade guard never pulls a unique out of its slot, so a better find has nowhere to go on
 * the body and no business riding along in the pack either: the stash banks it and the pack stays
 * free for loot. The worn item is scored the same way the upgrade logic scores it, so a piece the
 * bot would never wear over the unique does not earn a stash slot.
 */
bool BeatsWornUnique(const Player &player, const Item &item)
{
	if (item._iMagical == ITEM_QUALITY_UNIQUE || !item._iIdentified)
		return false;   // uniques have their own deposit rule; a nameless piece cannot be judged
	if (!player.CanUseItem(item))
		return false;   // not the hero's class or not enough strength: never an upgrade
	const inv_body_loc slot = TargetSlotFor(player, item);
	if (slot == NUM_INVLOC)
		return false;   // no slot of its kind is open (a one-hander against a two-hander)
	bool uniqueSlot = player.InvBody[slot]._iMagical == ITEM_QUALITY_UNIQUE;
	if (slot == INVLOC_HAND_LEFT || slot == INVLOC_HAND_RIGHT) {
		// Either hand counts: the pair is worn together, and a shield sits beside a unique sword.
		uniqueSlot = uniqueSlot
		    || player.InvBody[INVLOC_HAND_LEFT]._iMagical == ITEM_QUALITY_UNIQUE
		    || player.InvBody[INVLOC_HAND_RIGHT]._iMagical == ITEM_QUALITY_UNIQUE;
	}
	if (!uniqueSlot)
		return false;
	const int worn = WornScoreFor(player, item);
	if (worn <= 0)
		return false;
	return GearScore(player, item) > worn;
}

/** @brief Print what the stash policy makes of every equippable piece in the pack (dev probe). */
void TraceStashPolicy(const Player &player);

/** @brief Verification hook: DEVX_GIVE_GEAR=1 wears a unique and drops plain pieces in the pack. */
void DevxGiveGearFromEnv(Player &player)
{
	static bool devGiven = false;
	if (devGiven)
		return;
	devGiven = true;
	const char *const flag = std::getenv("DEVX_GIVE_GEAR");
	if (flag == nullptr || flag[0] == '\0' || flag[0] == '0')
		return;

	// Wear one unique per body slot we can fill, so the policy below has something to beat.
	// Base item for a unique is found the same way SpawnUnique() does it: by the unique's UIItemId.
	const _unique_items worn[] = { UITEM_GRISWOLD, UITEM_ARMOFVAL, UITEM_STEELVEIL, UITEM_DEFENDER };
	int wornCount = 0;
	for (const _unique_items uid : worn) {
		int baseIndex = -1;
		for (int idx = 0; idx < static_cast<int>(AllItemsList.size()); idx++) {
			if (AllItemsList[idx].iItemId == UniqueItems[uid].UIItemId) {
				baseIndex = idx;
				break;
			}
		}
		if (baseIndex < 0)
			continue;
		Item uniq {};
		GetItemAttrs(uniq, static_cast<_item_indexes>(baseIndex), 1);
		SetupUniqueItem(player, uniq, uid);
		SetupItem(uniq);
		uniq._iIdentified = true; // a worn unique is identified in play; unidentified pieces score 0
		if (uniq.isEmpty() || !player.CanUseItem(uniq))
			continue;
		const inv_body_loc slot = TargetSlotFor(player, uniq);
		if (slot == NUM_INVLOC || !player.InvBody[slot].isEmpty())
			continue;
		player.InvBody[slot] = uniq;
		TraceFmt("bot: dev wearing %s in slot %d, score %d", uniq._iIName, static_cast<int>(slot), GearScore(player, uniq));
		wornCount++;
	}

	// Plain (non-unique) pieces for the slots we just filled, straight from the item table.
	int given = 0;
	const int total = static_cast<int>(AllItemsList.size());
	for (int idx = 0; idx < total && given < 8; idx++) {
		Item cand {};
		GetItemAttrs(cand, static_cast<_item_indexes>(idx), 1);
		if (cand.isEmpty() || cand._iMagical != ITEM_QUALITY_NORMAL)
			continue;
		if (cand._iClass != ICLASS_WEAPON && cand._iClass != ICLASS_ARMOR)
			continue;
		const inv_body_loc slot = TargetSlotFor(player, cand);
		if (slot == NUM_INVLOC || player.InvBody[slot].isEmpty() || player.InvBody[slot]._iMagical != ITEM_QUALITY_UNIQUE)
			continue;
		cand._iIdentified = true;
		if (!AutoPlaceItemInInventory(player, cand))
			continue;
		TraceFmt("bot: dev gave %s in slot %d: score %d vs worn unique %d", cand._iIName, static_cast<int>(slot), GearScore(player, cand), GearScore(player, player.InvBody[slot]));
		given++;
	}
	TraceFmt("bot: dev wore %d uniques, gave %d plain pieces, cells %d", wornCount, given, FreeInventoryCells(player));
	TraceStashPolicy(player);
}

/** @brief Print what the stash policy makes of every equippable piece in the pack (dev probe). */
void TraceStashPolicy(const Player &player)
{
	static const bool probe = std::getenv("DEVX_STASH_PROBE") != nullptr;
	if (!probe)
		return;
	for (int i = 0; i < player._pNumInv; i++) {
		const Item &item = player.InvList[i];
		if (item.isEmpty())
			continue;
		const inv_body_loc slot = TargetSlotFor(player, item);
		if (slot == NUM_INVLOC)
			continue;
		TraceFmt("bot: policy slot %d %s: worn unique %d, score %d vs worn %d -> %s", static_cast<int>(slot),
		    item._iIName, player.InvBody[slot]._iMagical == ITEM_QUALITY_UNIQUE ? 1 : 0,
		    GearScore(player, item), WornScoreFor(player, item), BeatsWornUnique(player, item) ? "stash" : "carry");
	}
}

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
		if (item._iClass == ICLASS_QUEST)
			continue;   // a quest piece is carried to its buyer, never banked
		if (item._iMagical == ITEM_QUALITY_UNIQUE)
			return true;
		if (item._iMiscId == IMISC_BOOK && !player.CanUseItem(item))
			return true;
		if (BeatsWornUnique(player, item))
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
	TraceStashPolicy(player);
	for (int i = player._pNumInv - 1; i >= 0; i--) {
		const Item &item = player.InvList[i];
		if (item.isEmpty())
			continue;
		if (item._iClass == ICLASS_QUEST)
			continue;   // quest pieces stay with the hero (see HasStashableItem)
		const bool unique = item._iMagical == ITEM_QUALITY_UNIQUE;
		const bool unreadableBook = item._iMiscId == IMISC_BOOK && !player.CanUseItem(item);
		const bool beatsWornUnique = BeatsWornUnique(player, item);
		if (!unique && !unreadableBook && !beatsWornUnique)
			continue;
		bool placed = AutoPlaceItemInStash(player, item, true);
		if (!placed && unique && MakeStashRoom(player))
			placed = AutoPlaceItemInStash(player, item, true);
		if (placed) {
			if (unique)
				TraceFmt("bot: unique %s (value %d, identified %d) is in the stash", item._iIName, item._iIvalue, item._iIdentified ? 1 : 0);
			else if (beatsWornUnique)
				// The upgrade guard keeps the unique in its slot, so this is the only home the
				// better piece gets; saying so in the trace is how the policy is checked live.
				TraceFmt("bot: %s (score %d) beats the worn unique (score %d), banked instead of carried", item._iIName,
				    GearScore(player, item), WornScoreFor(player, item));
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
