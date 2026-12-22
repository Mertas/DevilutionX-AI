/**
 * @file bot/shops.cpp
 *
 * Implementation of the vendor visit bookkeeping.
 */
#include "bot/shops.h"

#include "utils/log.hpp"

#include "towners.h"

#include "qol/stash.h"

#include "inv.h"

#include "bot/stash.h"

#include "monster.h"

#include "engine/path.h"

#include "bot/move.h"
#include "bot/nav.h"

#include <cstdio>

#include "bot/gear.h"
#include "bot/loot.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/trace.h"
#include "diablo.h"

namespace devilution::bot {

/** @brief Vendor the errand is walking to, as the panel calls him. */
const char *VendorName(ShopTask task)
{
	switch (task) {
	case ShopTask::Sell:
	case ShopTask::Repair:
	case ShopTask::Upgrade:
		return "the smith";
	case ShopTask::Potions:
	case ShopTask::Heal:
		return "Pepin";
	case ShopTask::SellMisc:
		return "Adria";
	case ShopTask::Identify:
		return "Cain";
	case ShopTask::Stash:
		return "Gillian";
	default:
		return "the counter";
	}
}

/** @brief What the errand is doing once the counter is open. */
const char *TaskAction(ShopTask task)
{
	switch (task) {
	case ShopTask::Sell: return "selling loot";
	case ShopTask::SellMisc: return "selling flasks and scrolls";
	case ShopTask::Repair: return "repairing gear";
	case ShopTask::Upgrade: return "looking for an upgrade";
	case ShopTask::Potions: return "buying potions";
	case ShopTask::Identify: return "identifying items";
	case ShopTask::Heal: return "being healed";
	case ShopTask::Stash: return "sorting the stash";
	default: return "at the counter";
	}
}

/** @brief Book-keeping once the hero is done at a counter. */
void FinishShopVisit()
{
	char line[176];
	std::snprintf(line, sizeof(line), "bot: shop done, sold %d bought %d earned %d spent %d, purse %d",
	    shop.sold, shop.bought, shop.goldEarned, shop.spent, MyPlayer->_pGold);
	Trace(line);
	// A one-line summary in the panel: what the visit actually produced, no coordinates.
	char summary[176];
	switch (shop.task) {
	case ShopTask::Sell:
	case ShopTask::SellMisc:
		if (shop.sold > 0)
			std::snprintf(summary, sizeof(summary), "sold %d item%s for %d gold", shop.sold, shop.sold == 1 ? "" : "s", shop.goldEarned);
		else
			std::snprintf(summary, sizeof(summary), "nothing to sell here");
		break;
	case ShopTask::Potions:
		std::snprintf(summary, sizeof(summary), "bought %d potion%s for %d gold", shop.bought, shop.bought == 1 ? "" : "s", shop.spent);
		break;
	case ShopTask::Upgrade:
		std::snprintf(summary, sizeof(summary), "bought an upgrade for %d gold", shop.spent);
		break;
	case ShopTask::Identify:
		std::snprintf(summary, sizeof(summary), "identified gear for %d gold", shop.spent);
		break;
	case ShopTask::Repair:
		std::snprintf(summary, sizeof(summary), "repaired gear for %d gold", shop.spent);
		break;
	case ShopTask::Heal:
		std::snprintf(summary, sizeof(summary), "healed at Pepin");
		break;
	case ShopTask::Stash:
		std::snprintf(summary, sizeof(summary), "stashed %d item%s and %d gold", shop.sold, shop.sold == 1 ? "" : "s", shop.spent);
		break;
	default:
		std::snprintf(summary, sizeof(summary), "counter closed");
		break;
	}
	SetStatusHold(summary, 240);
	// The chronicle keeps only the visits that actually produced something.
	const bool noteworthy = shop.task == ShopTask::Upgrade || shop.task == ShopTask::Identify || shop.task == ShopTask::Repair
	    || shop.task == ShopTask::Heal || (shop.task == ShopTask::Potions && shop.bought > 0)
	    || ((shop.task == ShopTask::Sell || shop.task == ShopTask::SellMisc || shop.task == ShopTask::Stash) && shop.sold > 0);
	if (noteworthy)
		NoteMoment(summary, UiFlags::ColorUiSilverDark);
	// Remember that this counter is done, so the bot walks away instead of turning back.
	shop.goalSet = false;
	if (shop.task == ShopTask::Sell) {
		townSoldOut = true;
		gearSaleWanted = false;             // the old gear trip has been served
		if (shop.sold > 0) {
			packFull = false;               // the pack is lighter: loot may fit again
			// The sale just filled the purse: let Cain look again, so a worn magic hat that
			// was too expensive before the sale is identified with the new gold.
			if (HasUnidentifiedWorn(*MyPlayer) || FindUnidentifiedToIdentify(*MyPlayer) >= 0)
				townIdentifyDone = false;
		} else {
			// The smith wanted none of it. Walking home again for the same pack would only
			// repeat the trip, so the pack-space errand goes quiet for a while.
			restockFailedTick = ticks;
		}
	}
	if (shop.task == ShopTask::Potions) {
		StockBelt(*MyPlayer);               // the bought potions go to the belt, not the pack
		if (CountManaPotions(*MyPlayer) >= BotManaStock())
			townManaDone = true;
		if (shop.bought == 0) {
			townPotionsDone = true;
			// An empty shelf at Adria (potionGoal 0) must not turn the mana errand into a walk
			// back and forth: the next town visit asks again. Pepin's empty shelf is a healing
			// errand and says nothing about the blue stock, so it must not cancel that errand.
			if (shop.potionGoal == 0)
				townManaDone = true;
		}
	}
	if (shop.task == ShopTask::Upgrade) {
		if (MyPlayer != nullptr)
			WearBestGear(*MyPlayer);        // the piece that was just bought goes on the body
		townUpgradeDone = true;             // one upgrade per visit: no re-opening the smith
	}
	if (shop.task == ShopTask::Identify)
		townIdentifyDone = true;
	if (shop.task == ShopTask::Repair) {
		townRepairDone = true;
		TraceFmt("bot: repair errand done (spent %d, purse %d)", shop.spent, MyPlayer != nullptr ? MyPlayer->_pGold : 0);
	}
	if (shop.task == ShopTask::SellMisc)
		townSellMiscDone = true;
	if (shop.task == ShopTask::Stash)
		townStashDone = true;
	if (shop.task == ShopTask::Heal) {
		// Only a hero who is actually mended above the errand threshold counts this as
		// done: marking it on a visit that never reached the counter is what sent her
		// back down half-dead, straight into the same loop.
		if (MyPlayer->_pHitPoints * 10 >= MyPlayer->_pMaxHP * 7) {
			townHealDone = true;
			healFailedTick = -1;
		} else {
			healFailedTick = ticks;
		}
	}
	shop = ShopVisit {};
}



void BeginShopTask(ShopTask task, int potionGoal, bool wantPortal)
{
	shop.task = task;
	shop.potionGoal = potionGoal;
	shop.wantPortal = wantPortal;
	shop.startTick = ticks;
	shop.actionTick = ticks;
}

bool ArenaShopStep(Player &player)
{
	// One round of business per hall: sell the boss's junk, then top the flasks back up
	// from the keeper's shelves. The tried-flags reset with the depth, so a counter that
	// refused (no keeper, no stock, nothing to sell) is not retried all hall long.
	static int arenaShopDepth = -1;
	static bool sellTried = false;
	static bool healTried = false;
	static bool manaTried = false;
	const int depth = ArenaRunHall();
	if (depth != arenaShopDepth) {
		arenaShopDepth = depth;
		sellTried = false;
		healTried = false;
		manaTried = false;
	}
	if (shop.task != ShopTask::None)
		return ShopStep(player);
	if (!sellTried && FindJunk(player) >= 0) {
		sellTried = true;
		BeginShopTask(ShopTask::Sell);
		return ShopStep(player);
	}
	if (!healTried && UsesHealthPotions(player) && CountHealingPotions(player) < BotPotionStock() && FindSupply(player, true, false) >= 0) {
		healTried = true;
		BeginShopTask(ShopTask::Potions, BotPotionStock());
		return ShopStep(player);
	}
	if (!manaTried && UsesManaPotions(player) && CountManaPotions(player) < BotManaStock() && FindSupply(player, false, true) >= 0) {
		manaTried = true;
		BeginShopTask(ShopTask::Potions, 0, true);
		return ShopStep(player);
	}
	return false;
}

/**
 * @brief Pick the free tile beside the vendor the hero should walk to.
 *
 * Pepin stands behind his counter: several neighbours are plain floor yet sealed inside the
 * stall. Choosing by distance alone made the hero walk at that wall until the visit timed out,
 * so only tiles the route search really reaches count. Sides already written off are skipped;
 * when every side is gone the list restarts so the hero keeps moving.
 * @return false when no side of the counter is reachable right now.
 */
bool ChooseShopGoal(Player &player, Point vendor)
{
	shop.goal = vendor;
	int best = 1 << 20;
	bool found = false;
	for (const Direction dir : AllDirections) {
		const Point next = vendor + dir;
		if (!InDungeonBounds(next) || !PosOkPlayer(player, next))
			continue;
		bool bad = false;
		for (int i = 0; i < shop.badGoals; i++) {
			if (shop.badGoal[i] == next)
				bad = true;
		}
		if (bad)
			continue;
		const int distance = player.position.tile.WalkingDistance(next);
		if (distance >= best || !ReachableTo(player, next))
			continue;
		best = distance;
		shop.goal = next;
		found = true;
	}
	if (!found)
		return false;
	shop.goalSet = true;
	TraceFmt("bot: shop goal (%d,%d), vendor (%d,%d), from (%d,%d)", shop.goal.x, shop.goal.y, vendor.x, vendor.y,
	    player.position.tile.x, player.position.tile.y);
	return true;
}

/**
 * @brief Walk to the free tile beside the counter, and give up on sides that cannot be reached.
 *
 * Walking across Tristram honestly takes thousands of ticks (the river forces a long detour to
 * the bridge), so the clock only runs while the hero is not making progress. Whether the hero
 * is advancing is a question about the route, not about the straight line to the counter.
 */
void WalkToCounter(Player &player, Point vendor)
{
	if (IsBusy(player))
		return;
	wantsMove = true;
	// The towner herself stands on her tile, so walking "to the vendor" would mean
	// walking into a body the pathfinder refuses. Aim at the closest free tile beside her.
	if (shop.goalSet && ticks % 300 == 0)
		TraceFmt("bot: walking to towner %d at (%d,%d), goal (%d,%d), dist %d", static_cast<int>(shop.task), vendor.x, vendor.y, shop.goal.x, shop.goal.y, static_cast<int>(player.position.tile.WalkingDistance(vendor)));
	if (!shop.goalSet && !ChooseShopGoal(player, vendor)) {
		shop.badGoals = 0;
		shop.goalSet = false;
		return;
	}
	if (ticks % 25 == 0)
		TraceFmt("bot: shop walking to vendor, self=(%d,%d) goal=(%d,%d) dist %d", player.position.tile.x, player.position.tile.y, shop.goal.x, shop.goal.y, static_cast<int>(player.position.tile.WalkingDistance(vendor)));
	// Whether the hero is making progress is a question about the route, not about the
	// straight line to the counter. Tristram's river forces a detour that takes her
	// *away* from the smith for hundreds of ticks (the old test read that as failure,
	// picked another side of the counter and sent her back and forth across the bridge
	// until the errand timed out). A side that cannot be routed to at all is the one
	// worth giving up on.
	if (!PathTo(player, shop.goal, true)) {
		TraceFmt("bot: no route to the counter side (%d, %d), trying another", shop.goal.x, shop.goal.y);
		if (shop.badGoals < 8)
			shop.badGoal[shop.badGoals++] = shop.goal;
		if (shop.task == ShopTask::Heal && shop.badGoals >= 4)
			healFailedTick = ticks;
		shop.goalSet = false;
	}
	return;
}

/**
 * @brief One frame at the vendor counter, driven through the real store window.
 *
 * The visit is a small state machine over the engine's own store handlers: walk to the
 * towner, open his menu, put the cursor on the wanted entry, press Enter, then work the
 * list item by item and confirm every single trade. The engine keeps the purse, the
 * stock and the pack in sync, so nothing here can cheat around the counter.
 * @return true while the visit is still going on.
 */
bool ShopStep(Player &player)
{
	if (shop.task == ShopTask::None)
		return false;
	if (shop.bornTick == 0)
		shop.bornTick = ticks;
	// The walk clock below is reset every time the hero steps onto a new tile, which is
	// right for crossing Tristram and wrong for a walk that never arrives: a hero pacing
	// between two tiles forever never ran out of clock, kept the errand active (so the town
	// visit cap could not end the trip either) and lived in town for good. The errand also
	// has an absolute cap.
	if (ticks - shop.startTick > ShopVisitLimit || ticks - shop.bornTick > ShopVisitLimit * 3) {
		// A visit that ran out of clock proves nothing about the counter: the hero may have
		// been bounced off a wall on the way. Marking the errand "done" here is what sent her
		// away half-dead, down the stairs and straight back up again.
		Trace("bot: shop visit took too long, walking away");
		StoreESC();
		StoreESC();
		StoreESC();
		if (shop.task == ShopTask::Heal)
			healFailedTick = ticks;
		shop = ShopVisit {};
		shopRetryTick = ticks + ShopRetryDelay;
		return false;
	}

	const bool potions = shop.task == ShopTask::Potions;
	const bool heal = shop.task == ShopTask::Heal;
	const bool identify = shop.task == ShopTask::Identify;
	const bool stash = shop.task == ShopTask::Stash;
	const bool sellMisc = shop.task == ShopTask::SellMisc;
	const bool repair = shop.task == ShopTask::Repair;
	Point vendor {};
	int townerType = TOWN_SMITH;
	if (heal || (potions && !shop.wantPortal))
		townerType = TOWN_HEALER;
	else if (potions || sellMisc)
		townerType = TOWN_WITCH;
	else if (identify)
		townerType = TOWN_STORY;
	else if (stash)
		townerType = TOWN_BMAID;
	if (gbArenaMode) {
		// Arena: the counter is the keeper beside the red portal, not a Tristram towner.
		vendor = ArenaNpcTile();
		if (vendor.x < 0) {
			TraceFmt("bot: arena shop - the keeper is gone, the errand is dropped");
			FinishShopVisit();
			return false;
		}
	} else if (!TownerTile(townerType, vendor)) {
		TraceFmt("bot: no tile for towner type %d, the errand is dropped", townerType);
		FinishShopVisit();
		return false;
	}
	// The storage window is a panel, not a counter: once Gillian opens it there is nothing
	// to walk to. Deposit and close.
	if (stash && IsStashOpen) {
		if (BotUseStash())
			DepositToStash(player);
		IsStashOpen = false;
		invflag = false;
		FinishShopVisit();
		return false;
	}
	// Walking across Tristram honestly takes thousands of ticks (the river forces a long
	// detour to the bridge), so the clock only runs while the hero is not making progress.
	if (player.position.tile != shop.lastTile) {
		shop.lastTile = player.position.tile;
		shop.startTick = ticks;
	}

	// A real hero has to stand at the counter before the menu opens at all. The counter
	// tile is chosen once per visit: re-picking the nearest free tile on every tick made
	// the hero trade places around the vendor and pace in a circle for ever.
	if (ActiveStore == TalkID::None && player.position.tile.WalkingDistance(vendor) > 2 && player.position.tile != shop.goal) {
		char walking[96];
		std::snprintf(walking, sizeof(walking), "walking to %s", VendorName(shop.task));
		SetStatusHold(walking, 60);
		WalkToCounter(player, vendor);
		return true;
	}

	// Keystrokes are spaced out, so the counter appears and scrolls like a real one.
	if (ticks - shop.actionTick < ShopKeyDelay)
		return true;
	shop.actionTick = ticks;

	// Talking to the towner opens his menu; StartStore() is exactly what his talk does.
	if (ActiveStore == TalkID::None) {
		TraceFmt("bot: shop counter opened for task %d, dist %d", static_cast<int>(shop.task), static_cast<int>(player.position.tile.WalkingDistance(vendor)));
		if (heal || (potions && !shop.wantPortal))
			StartStore(TalkID::Healer);
		else if (potions || sellMisc)
			StartStore(TalkID::Witch);
		else if (repair)
			StartStore(TalkID::Smith);
		else if (identify)
			StartStore(TalkID::Storyteller);
		else if (stash)
			StartStore(TalkID::Barmaid);
		else
			StartStore(TalkID::Smith);
		return true;
	}

	// The counter is open: the panel says what the errand is doing there.
	if (stash)
		SetStatusHold(IsStashOpen ? "putting things in the stash" : "sorting the stash", 60);
	else
		SetStatusHold(TaskAction(shop.task), 60);

	// Pepin mends the hero inside StartHealer() the moment the counter opens, so the Heal
	// errand only has to close the window again. The potions errand buys at his counter.
	if (ActiveStore == TalkID::Healer) {
		if (potions)
			return ShopHealerMenuStep();
		TraceFmt("bot: healer mended the hero, hp %d of %d", player._pHitPoints, player._pMaxHP);
		StoreESC();
		FinishShopVisit();
		return false;
	}
	if (potions && !shop.wantPortal && ActiveStore == TalkID::HealerBuy)
		return ShopHealerRackStep(player);

	if (ActiveStore == TalkID::Smith || ActiveStore == TalkID::Witch || ActiveStore == TalkID::Storyteller || ActiveStore == TalkID::Barmaid)
		return ShopVendorMenuStep(player);

	// Cain shows what the item turned out to be on its own screen; close it to return to
	// the list and carry on with the next piece.
	if (shop.task == ShopTask::Identify && ActiveStore == TalkID::StorytellerIdentifyShow) {
		StoreESC();
		return true;
	}

	if (ActiveStore == TalkID::Confirm)
		return ShopConfirmStep(player);

	// The vendor refuses: no gold, no room in the pack. Close up and walk away.
	if (ActiveStore == TalkID::NoMoney || ActiveStore == TalkID::NoRoom) {
		Trace(ActiveStore == TalkID::NoMoney ? "bot: the vendor wants more gold than the purse holds" : "bot: the pack has no room for it");
		StoreESC();                     // dialog -> list
		StoreESC();                     // list -> menu
		shop.listDone = true;
		return true;
	}

	if (shop.task == ShopTask::Identify && ActiveStore == TalkID::StorytellerIdentify)
		return ShopIdentifyListStep(player);

	if (shop.task == ShopTask::Repair && ActiveStore == TalkID::SmithRepair)
		return ShopRepairListStep(player);

	if ((shop.task == ShopTask::Sell && ActiveStore == TalkID::SmithSell) || (shop.task == ShopTask::SellMisc && ActiveStore == TalkID::WitchSell))
		return ShopSellListStep(player);

	if (shop.task == ShopTask::Potions && ActiveStore == TalkID::WitchBuy)
		return ShopPotionsRackStep(player);

	if (shop.task == ShopTask::Upgrade && (ActiveStore == TalkID::SmithBuy || ActiveStore == TalkID::SmithPremiumBuy))
		return ShopUpgradeRackStep(player);

	return true;
}

/** @brief Put the cursor on the wanted menu line of the vendor's own menu and open it.
 * @return true while the visit is still going on. */
bool ShopVendorMenuStep(Player &player)
{
	const bool potions = shop.task == ShopTask::Potions;
	const bool sellMisc = shop.task == ShopTask::SellMisc;
	const bool repair = shop.task == ShopTask::Repair;
	const bool identify = shop.task == ShopTask::Identify;
	const bool stash = shop.task == ShopTask::Stash;
	if (shop.listDone) {
		// The upgrade errand has two racks at the smith. Finishing the basic one used to
		// end the visit, so a hero whose affordable upgrade stood on the basic shelf was
		// never offered it: the premium rack was the only one ever browsed.
		if (shop.task == ShopTask::Upgrade && !shop.triedBasic && shop.bought == 0) {
			shop.triedBasic = true;
			shop.listDone = false;
			shop.menuEntered = false;
		} else {
			StoreESC();                 // close the vendor menu
			FinishShopVisit();
			return false;
		}
	}
	int entry = 12;
	if (shop.task == ShopTask::Sell || sellMisc)
		entry = 16;
	else if (repair)
		entry = 18;                     // Griswold: "Repair items" is the line at 18
	else if (potions || identify || stash)
		entry = 14;
	else if (shop.task == ShopTask::Upgrade)
		entry = shop.triedBasic ? 14 : 12;
	const int line = StoreBotLine();
	if (line < 0) {
		TraceFmt("bot: shop menu has no cursor line (store %d), closing", static_cast<int>(ActiveStore));
		StoreESC();
		return true;
	}
	TraceFmt("bot: shop menu line %d, want %d", line, entry);
	if (line == entry) {
		// Enter on an empty rack (an empty premium shelf, a sold-out potion counter) does
		// not open anything: ActiveStore stays the menu and the same line is offered next
		// tick. Pressing Enter again for ever was the old behaviour; treat the second
		// attempt as "nothing here" and walk away.
		if (shop.menuEntered) {
			Trace("bot: this counter has nothing on that shelf, leaving");
			StoreESC();
			FinishShopVisit();
			return false;
		}
		shop.menuEntered = true;
		StoreEnter();
		shop.lastCursor = -1;
		return true;
	}
	shop.menuEntered = false;
	if (line < entry)
		StoreDown();
	else
		StoreUp();
	return true;
}

/** @brief Tile of the first towner of the given type. */
bool TownerTile(int type, Point &result)
{
	for (int i = 0; i < NUM_TOWNERS; i++) {
		if (Towners[i]._ttype != type)
			continue;
		result = Towners[i].position;
		return true;
	}
	return false;
}

/** @brief Confirm the pending trade: count it, press Enter, keep the visit alive. */
bool ShopConfirmStep(Player &player)
{
	if ((shop.task == ShopTask::Sell || shop.task == ShopTask::SellMisc) && shop.sellSlot >= 0 && shop.sellSlot < player._pNumInv)
		shop.goldEarned += SellPrice(player.InvList[shop.sellSlot]);
	if (shop.task == ShopTask::Potions || shop.task == ShopTask::Upgrade || shop.task == ShopTask::Repair)
		shop.spent += shop.buyPrice;
	StoreEnter();
	if (shop.task == ShopTask::Sell || shop.task == ShopTask::SellMisc)
		++shop.sold;
	else if (shop.task == ShopTask::Potions || shop.task == ShopTask::Upgrade || shop.task == ShopTask::Repair)
		++shop.bought;
	shop.lastCursor = -1;           // the list is rebuilt, so the scan starts over
	return true;
}

/** @brief Work Cain's identify list: one entry per unidentified item, confirmed one at a time. */
bool ShopIdentifyListStep(Player &player)
{
	// One identification costs 100 gold; a purse that cannot pay another fee must leave the
	// list instead of pressing Enter and eating Cain's "not enough gold" dialog again.
	if (player._pGold < IdentifyCost) {
		shop.listDone = true;
		StoreESC();
		return true;
	}
	const int cursor = StoreBotCursorIndex();
	const int slot = (cursor >= 0 && cursor < 48) ? PlayerItemIndexes[cursor] : -1;
	if (slot >= 0 && slot < player._pNumInv) {
		const Item &item = player.InvList[slot];
		if (item._iMagical != ITEM_QUALITY_NORMAL && !item._iIdentified) {
			StoreEnter();           // asks "identify this?"
			return true;
		}
	}
	// Cain's list also contains the worn pieces (negative indices): a magic hat the bot
	// put on stays unidentified for ever if only the pack is scanned. Nothing in the
	// engine's list marks the body slots, so map them here and identify them too.
	if (slot < 0) {
		const int bodySlot = BodySlotForListIndex(slot);
		if (bodySlot >= 0) {
			const Item &worn = player.InvBody[bodySlot];
			if (!worn.isEmpty() && worn._iMagical != ITEM_QUALITY_NORMAL && !worn._iIdentified) {
				StoreEnter();   // asks "identify this?"
				return true;
			}
		}
	}
	if (cursor < 0 || cursor == shop.lastCursor) {
		shop.listDone = true;
		StoreESC();
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief Work the smith's repair list and accept every repair he offers. */
bool ShopRepairListStep(Player &player)
{
	const int cursor = StoreBotCursorIndex();
	const int slot = (cursor >= 0 && cursor < 48) ? PlayerItemIndexes[cursor] : -1;
	const Item *item = nullptr;
	if (slot >= 0 && slot < player._pNumInv) {
		item = &player.InvList[slot];
	} else if (slot < 0) {
		const int bodySlot = BodySlotForListIndex(slot);
		if (bodySlot >= 0)
			item = &player.InvBody[bodySlot];
	}
	if (item != nullptr && item->_iMaxDur > 0 && item->_iDurability < item->_iMaxDur) {
		shop.buyPrice = item->_iIvalue;
		StoreEnter();               // asks "repair this for N gold?"
		return true;
	}
	if (cursor < 0 || cursor == shop.lastCursor) {
		shop.listDone = true;
		StoreESC();
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief Sell every wanted item from the smith's/Adria's sell list, belt items included. */
bool ShopSellListStep(Player &player)
{
	const int cursor = StoreBotCursorIndex();
	// No item row under the cursor: the highlight reached the list's "Back" button (or the
	// short end of a list that was just rebuilt by a sale). There is no stock index here -
	// and -1 would read as belt slot 0, which is exactly how a single sale ended the visit.
	if (cursor < 0) {
		// A sale rebuilds the list and the highlight starts over at the top, so the walk ended at the
		// first "Back" while the pack still held junk - "sold almost nothing in town", twice in a row.
		// Re-open the list while there is something to sell, a few rounds at most.
		if (shop.sellRounds < 4 && FindJunk(player) >= 0) {
			++shop.sellRounds;
			shop.lastCursor = -1;
			shop.listDone = false;
			TraceFmt("bot: sell list restarted, junk still in the pack (%d)", FindJunk(player));
			StoreESC();             // back to the vendor menu, the Sell entry is taken again
			return true;
		}
		shop.listDone = true;       // cursor stopped moving: nothing else to sell
		StoreESC();                 // back to the vendor menu
		return true;
	}
	const int slot = (cursor < 48) ? PlayerItemIndexes[cursor] : -1;
	// The sell list ends with the belt, where an item is listed under -(index + 1);
	// looking only at InvList skipped belt potions entirely (the warrior's mana flasks
	// were never sold). Negative indices in a *sell* list are the belt, not the body.
	const Item *listed = nullptr;
	int packSlot = -1;
	if (slot >= 0 && slot < player._pNumInv) {
		listed = &player.InvList[slot];
		packSlot = slot;
	} else if (slot < 0 && -slot <= MaxBeltItems) {
		listed = &player.SpdList[-slot - 1];
	}
	const bool wants = listed != nullptr && !listed->isEmpty()
	    && (shop.task == ShopTask::Sell ? IsJunk(player, *listed) : IsMiscJunk(player, *listed));
	if (wants) {
		// One line per piece the list offers: the trace then shows *what* the visit sold (mana
		// flask, staff, worn-out gear) instead of only a gold total at the end.
		TraceFmt("bot: selling %s at %s for %d, purse %d", listed->_iIName,
		    shop.task == ShopTask::Sell ? "the smith" : "Adria", SellPrice(*listed), player._pGold);
		shop.sellSlot = packSlot;   // -1 for a belt item: the engineer's price is cosmetic
		StoreEnter();               // asks "sell this for N gold?"
		return true;
	}
	// The cursor stopped moving (the list wrapped or the highlight is stuck): nothing else
	// worth selling is on it. Pressing StoreDown again would walk the same rows until the
	// visit timer ran out.
	if (cursor == shop.lastCursor) {
		shop.listDone = true;
		StoreESC();                 // back to the vendor menu
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief Adria's rack: the town-portal scrolls of the last potions stage. */
bool ShopPotionsRackStep(Player &player)
{
	const int cursor = StoreBotCursorIndex();
	Item *stock = (cursor >= 0 && cursor < WITCH_ITEMS) ? &WitchItems[cursor] : nullptr;
	const bool wantPortal = stock != nullptr && !stock->isEmpty() && stock->isScrollOf(SpellID::TownPortal)
	    && shop.wantPortal && CountPortalScrolls(player) < PortalScrollsWanted;
	// Adria pins a mana flask and a full-mana flask on her first two shelves (SpawnWitch), so
	// the same walk stocks the caster. Pack and belt are counted together, otherwise the visit
	// buys one flask and the next tick cannot see that the errand is already done.
	const bool wantMana = stock != nullptr && !stock->isEmpty()
	    && (stock->_iMiscId == IMISC_MANA || stock->_iMiscId == IMISC_FULLMANA)
	    && UsesManaPotions(player) && CountManaPotions(player) < BotManaStock();
	const bool wants = (wantPortal || wantMana) && player._pGold >= stock->_iIvalue && CanFitItemInInventory(player, *stock);
	if (wants) {
		shop.buyLine = cursor;
		shop.buyPrice = stock->_iIvalue;
		StoreEnter();               // asks "buy this for N gold?"
		return true;
	}
	if (cursor < 0 || cursor == shop.lastCursor) {
		shop.listDone = true;       // nothing worth buying further down
		StoreESC();
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief Pepin's rack: healing potions for the belt, up to the goal of the stage. */
bool ShopHealerRackStep(Player &player)
{
	const int cursor = StoreBotCursorIndex();
	const int count = static_cast<int>(sizeof(HealerItems) / sizeof(HealerItems[0]));
	Item *stock = (cursor >= 0 && cursor < count) ? &HealerItems[cursor] : nullptr;
	const bool wantHeal = stock != nullptr && !stock->isEmpty()
	    && (stock->_iMiscId == IMISC_HEAL || stock->_iMiscId == IMISC_FULLHEAL)
	    && UsesHealthPotions(player) && shop.potionGoal > 0 && CountHealingPotions(player) < shop.potionGoal;
	const bool wants = wantHeal && player._pGold >= stock->_iIvalue && CanFitItemInInventory(player, *stock);
	if (wants) {
		shop.buyLine = cursor;
		shop.buyPrice = stock->_iIvalue;
		StoreEnter();               // asks "buy this for N gold?"
		return true;
	}
	if (cursor < 0 || cursor == shop.lastCursor) {
		shop.listDone = true;       // nothing worth buying further down
		StoreESC();
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief The smith's rack: buy at most one piece that really beats what is worn. */
bool ShopUpgradeRackStep(Player &player)
{
	// One piece per body slot and visit: the piece bought sits in the pack until the counter
	// closes (the engine's auto-equip only fills an empty slot and WearBestGear may not shuffle
	// the pack while a store window is open), so the comparison against what is worn does not
	// change during the scan. A dressed hero stops after one purchase; a hero with empty slots
	// keeps going (weapon, armour, helm) but never twice for the same slot - that is how a
	// naked hero ended up with four suits of armour and no sword.
	const int missingSlots = MissingGearSlots(player);
	const int maxPurchases = missingSlots > 0 ? 3 : 1;
	if (shop.bought >= maxPurchases) {
		shop.listDone = true;
		StoreESC();
		return true;
	}
	const bool premium = ActiveStore == TalkID::SmithPremiumBuy;
	const int count = premium ? SMITH_PREMIUM_ITEMS : SMITH_ITEMS;
	Item *stock = premium ? PremiumItems : SmithItems;
	const int cursor = StoreBotCursorIndex();
	// The premium page is scrolled by *non-empty* items (ScrollSmithPremiumBuy skips the
	// holes), so its cursor is an ordinal, not an array index. Using it raw read a
	// different item's price and availability than the one Enter would buy.
	int index = cursor;
	if (premium && cursor >= 0) {
		int seen = 0;
		index = -1;
		for (int i = 0; i < count; i++) {
			if (PremiumItems[i].isEmpty())
				continue;
			if (seen == cursor) {
				index = i;
				break;
			}
			seen++;
		}
	}
	if (index >= 0 && index < count && !stock[index].isEmpty()) {
		Item &candidate = stock[index];
		const int worn = WornValueFor(player, candidate);
		const int score = GearScore(player, candidate);
		const int wornScore = WornScoreFor(player, candidate);
		const bool sameSlot = shop.bought > 0 && static_cast<int>(TargetSlotFor(player, candidate)) == shop.boughtSlot;
		const bool better = player.CanUseItem(candidate) && worn >= 0 && !sameSlot && BetterThanWorn(player, candidate);
		const bool affordable = player._pGold >= candidate._iIvalue + BotGoldReserve();
		const bool fits = CanFitItemInInventory(player, candidate);
		// One line per shelf piece looked at: the trace then shows why nothing was bought
		// (score too low, no gold, no room) instead of a silent "shop done, bought 0".
		if (shop.lastCursor != cursor || better) {
			TraceFmt("bot: smith rack %s: score %d worn %d, price %d purse %d, usable %d better %d fits %d", candidate._iIName,
			    score, wornScore, candidate._iIvalue, player._pGold, player.CanUseItem(candidate) ? 1 : 0, better ? 1 : 0, fits ? 1 : 0);
		}
		if (better && affordable && fits) {
			TraceFmt("bot: buying %s (score %d beats worn %d), price %d of purse %d", candidate._iIName, score, wornScore, candidate._iIvalue, player._pGold);
			if (shop.bought == 0)
				shop.boughtSlot = static_cast<int>(TargetSlotFor(player, candidate));
			shop.buyLine = index;
			shop.buyPrice = candidate._iIvalue;
			StoreEnter();
			return true;
		}
	}
	if (cursor < 0 || cursor == shop.lastCursor) {
		shop.listDone = true;
		StoreESC();
		return true;
	}
	shop.lastCursor = cursor;
	StoreDown();
	return true;
}

/** @brief Body slot a negative index in a store list stands for (Cain and the smith both list the worn pieces). */
int BodySlotForListIndex(int index)
{
	switch (index) {
	case -1: return INVLOC_HEAD;
	case -2: return INVLOC_CHEST;
	case -3: return INVLOC_HAND_LEFT;
	case -4: return INVLOC_HAND_RIGHT;
	case -5: return INVLOC_RING_LEFT;
	case -6: return INVLOC_RING_RIGHT;
	case -7: return INVLOC_AMULET;
	default: return -1;
	}
}

/** @brief Pepin's menu: 12 = talk, 14 = buy items, 18 = leave. Walk to "Buy items". */
bool ShopHealerMenuStep()
{
	if (shop.listDone) {
		StoreESC();
		FinishShopVisit();
		return false;
	}
	const int line = StoreBotLine();
	if (line < 0) {
		TraceFmt("bot: Pepin's menu has no cursor line, closing");
		StoreESC();
		return true;
	}
	constexpr int BuyLine = 14;
	if (line == BuyLine) {
		if (shop.menuEntered) {
			Trace("bot: Pepin has nothing on the shelf, leaving");
			StoreESC();
			FinishShopVisit();
			return false;
		}
		shop.menuEntered = true;
		StoreEnter();
		shop.lastCursor = -1;
		return true;
	}
	shop.menuEntered = false;
	if (line < BuyLine)
		StoreDown();
	else
		StoreUp();
	return true;
}

} // namespace devilution::bot
