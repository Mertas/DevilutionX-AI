/**
 * @file bot/shops.h
 *
 * The vendor visit: what the bot is doing at a counter, and the state of one visit. The
 * keystrokes go through the engine's own store window, so prices and refusals are real.
 */
#pragma once

#include "engine/point.hpp"
#include "stores.h"

#include "bot/state.h"

namespace devilution::bot {

/**
 * @brief What the bot is doing at a vendor counter.
 */
enum class ShopTask {
	None,
	Sell,      ///< offload ordinary loot at the smith
	Potions,   ///< restock healing potions and town-portal scrolls at Adria
	Upgrade,   ///< buy better gear from the smith
	Heal,      ///< have Pepin mend the hero's wounds
	Identify,  ///< have Cain identify the magical loot (free)
	Repair,    ///< have the smith repair worn and packed gear
	SellMisc,  ///< sell mana potions and unneeded scrolls at Adria
	Stash,     ///< put uniques, unreadable books and excess gold into the stash
};

/**
 * @brief One visit to a vendor, driven through the real store window.
 *
 * The bot walks up to the towner, opens his counter with StartStore() (that is what
 * talking to him does), moves the cursor with StoreDown()/StoreUp() exactly like the
 * arrow keys and confirms every item with StoreEnter(). Prices, the purse and the
 * "no money"/"no room" dialogs all come from the engine's own code.
 */
struct ShopVisit {
	ShopTask task = ShopTask::None;
	int actionTick = 0;     ///< last keystroke, so the counter visibly scrolls
	int startTick = 0;      ///< when the walk towards the vendor began
	int bornTick = 0;       ///< when the errand itself started: absolute cap, never reset
	Point lastTile {};      ///< last tile the hero stood on; walking resets the clock
	Point goal {};          ///< counter tile the hero walks to, chosen once per visit
	bool goalSet = false;
	int lastCursor = -1;    ///< cursor position on the previous keystroke
	Point badGoal[8] {};    ///< counter tiles that turned out to be walled off
	int badGoals = 0;
	int sellSlot = -1;      ///< pack slot the smith is being asked about
	int sellRounds = 0;     ///< times the sell list was re-opened for the junk still in the pack
	int buyLine = -1;       ///< stock index the vendor is being asked about
	int buyPrice = 0;       ///< price on the tag of the item being bought
	bool listDone = false;  ///< the list has been walked to its end
	bool menuEntered = false; ///< Enter was already pressed on this menu entry
	bool triedBasic = false;  ///< the smith's basic rack has been browsed for an upgrade
	int sold = 0;
	int bought = 0;
	int boughtSlot = -1;    ///< body slot filled by the first purchase of this visit (dressing up)
	int potionGoal = 0;   ///< 5 or 15 in the staged healing-potion errands
	bool wantPortal = false; ///< this potions visit is the 2-scrolls stage
	int goldEarned = 0;
	int spent = 0;
};


extern ShopVisit shop;
extern bool townSoldOut;
extern bool townPotionsDone;
extern bool townManaDone;
extern bool townUpgradeDone;
extern bool townHealDone;
extern bool townIdentifyDone;
extern bool townSellMiscDone;
extern bool townRepairDone;
extern bool townStashDone;
extern int shopRetryTick;
extern int healFailedTick;
extern int restockFailedTick;

extern ShopVisit shop;
extern bool townSoldOut;
extern bool townPotionsDone;
extern bool townManaDone;
extern bool townUpgradeDone;
extern bool townHealDone;
extern bool townIdentifyDone;
extern bool townSellMiscDone;
extern bool townRepairDone;
extern bool townStashDone;
extern int shopRetryTick;
extern int healFailedTick;
extern int restockFailedTick;

/** @brief Close the counter, record what the visit accomplished, forget the visit. */
void FinishShopVisit();

/** @brief Begin a counter errand: a new counter to walk to, a fresh keystroke clock. */
void BeginShopTask(ShopTask task, int potionGoal = 0, bool wantPortal = false);

/** @brief Pick the counter side the hero will stand on, one per visit. */
bool ChooseShopGoal(Player &player, Point vendor);

/** @brief Walk the hero to the chosen counter side. */
void WalkToCounter(Player &player, Point vendor);

/** @brief Walk the hero to the counter and drive the store window. */
bool ShopStep(Player &player);

/** @brief One keystroke of the vendor menu: find the wanted line, press Enter. */
bool ShopVendorMenuStep(Player &player);

/** @brief Tile the towner of this type stands on, false when there is none. */
bool TownerTile(int type, Point &result);

bool ShopConfirmStep(Player &player);

bool ShopIdentifyListStep(Player &player);

bool ShopRepairListStep(Player &player);

bool ShopSellListStep(Player &player);

bool ShopPotionsRackStep(Player &player);

bool ShopHealerRackStep(Player &player);

bool ShopUpgradeRackStep(Player &player);

bool ShopHealerMenuStep();

/** @brief Doll slot the n-th list entry refers to. */
int BodySlotForListIndex(int index);

} // namespace devilution::bot
