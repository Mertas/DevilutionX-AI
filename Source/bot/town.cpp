/**
 * @file bot/town.cpp
 *
 * Implementation of the town loop.
 */
#include "bot/town.h"

#include <algorithm>

#include "gamemenu.h"

#include "diablo.h"

#include "bot/explore.h"
#include "bot/items.h"

#include "itemdat.h"

#include "items.h"

#include "qol/stash.h"

#include "inv.h"

#include "stores.h"

#include "towners.h"

#include "quests.h"

#include "bot/monsters.h"

#include "bot/nav.h"

#include "bot/move.h"

#include "bot/loot.h"
#include "bot/shops.h"
#include "bot/stash.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "bot/pickup.h"
#include "bot/trace.h"
#include "minitext.h"

namespace devilution::bot {

TownStop townStop = TownStop::Stash;

/** @brief First errand the current stop still has work for; advances the stop when done. */
void PickTownTask(Player &player, bool identifyPending, bool savingForIdentify)
{
	DevxGiveGearFromEnv(player);

	if (ticks % 300 == 0)
		TraceFmt("bot: pick town task, stop %d, stashDone %d stashable %d junk %d identify %d gold %d", static_cast<int>(townStop), townStashDone ? 1 : 0, HasStashableItem(player) ? 1 : 0, FindJunk(player) >= 0 ? 1 : 0, identifyPending ? 1 : 0, player._pGold);
	for (int guard = 0; guard < 6 && shop.task == ShopTask::None; guard++) {
		switch (townStop) {
		case TownStop::Stash:
			if (BotUseStash() && !townStashDone && HasStashableItem(player))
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
			else if (!savingForIdentify && !townUpgradeDone && (IsUnarmed(player) || MissingGearSlots(player) > 0 || (BotBuyUpgrades() && HasUpgrade(player))))
				BeginShopTask(ShopTask::Upgrade);
			else if (identifyPending && !savingForIdentify && !townIdentifyDone)
				townStop = TownStop::Cain;      // the sale paid for Cain: name the loot now
			else
				townStop = TownStop::Healer;
			break;
		case TownStop::Healer:
			if (!townHealDone && player._pHitPoints * 10 < player._pMaxHP * 7)
				BeginShopTask(ShopTask::Heal);
			else if (!savingForIdentify && !townPotionsDone && UsesHealthPotions(player) && CountHealingPotions(player) < BotPotionStock() && FindSupply(player, true, false) >= 0)
				BeginShopTask(ShopTask::Potions, BotPotionStock());
			else
				townStop = TownStop::Witch;
			break;
		case TownStop::Witch:
			if (!townSellMiscDone && HasMiscJunk(player))
				BeginShopTask(ShopTask::SellMisc);
			else if (!savingForIdentify && !townManaDone && UsesManaPotions(player) && CountManaPotions(player) < BotManaStock())
				BeginShopTask(ShopTask::Potions, 0, true);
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




/** @brief Town errands: read books, sip potions, then do business at the real counters.
 *
 * Returns true while something worth doing is still left, so the caller keeps the hero
 * in town instead of walking back down with an empty belt or a pack full of junk.
 */
// ===== Town errands =====
/** @brief A quest item a towner asks for: what it is, who wants it, and the words of his line. */
struct QuestDelivery {
	_item_indexes item;
	int towner;        ///< -1 for the rune bomb: the farmer variant picks it per game
	TalkID store;
	const char *keyword;
	const char *name;
	quest_id quest;    ///< the quest the talk moves (success test for the in-place talks)
	bool consumes;     ///< the towner takes the piece (success = piece gone from hand)
};

/** @brief The town deliveries: what is handed over, to whom, in which order. */
constexpr QuestDelivery QuestDeliveries[] = {
	{ IDI_BANNER, TOWN_TAVERN, TalkID::Tavern, "sign", "Ogden's sign", Q_LTBANNER, true },
	{ IDI_ROCK, TOWN_SMITH, TalkID::Smith, "anvil", "the magic rock", Q_ROCK, true },
	{ IDI_ANVIL, TOWN_SMITH, TalkID::Smith, "anvil", "the Anvil of Fury", Q_ANVIL, true },
	{ IDI_MUSHROOM, TOWN_WITCH, TalkID::Witch, "mushroom", "the black mushroom", Q_MUSHROOM, true },
	{ IDI_FUNGALTM, TOWN_WITCH, TalkID::Witch, "tome", "the fungal tome", Q_MUSHROOM, true },
	// The brain goes to Pepin, not Adria: she only talks about it, he consumes it and makes
	// the grey elixir out of it (TalkToHealer). The elixir talk at the witch then cures the
	// quest without anything changing hands.
	{ IDI_BRAIN, TOWN_HEALER, TalkID::Healer, "brain", "the demon brain", Q_MUSHROOM, true },
	{ IDI_SPECELIX, TOWN_WITCH, TalkID::Witch, "elixir", "the grey elixir", Q_MUSHROOM, false },
	{ IDI_LAZSTAFF, TOWN_STORY, TalkID::Storyteller, "staff", "Lazarus's staff", Q_BETRAYER, true },
	{ IDI_MAPOFDOOM, TOWN_BMAID, TalkID::Barmaid, "map", "the map of doom", Q_GRAVE, false },
	{ IDI_RUNEBOMB, -1, TalkID::None, "rune", "the rune bomb", Q_FARMER, false },
	{ IDI_THEODORE, TOWN_GIRL, TalkID::None, "theodore", "Theodore", Q_GIRL, true },
	// The grey suit is a decoy (the cow farmer takes it and says nothing); the brown one is
	// the real trade (the Bovine Plate comes back). Both are consumed by the talk itself.
	{ IDI_GREYSUIT, TOWN_COWFARM, TalkID::None, "suit", "the grey suit", Q_JERSEY, true },
	{ IDI_BROWNSUIT, TOWN_COWFARM, TalkID::None, "suit", "the brown suit", Q_JERSEY, true },
};

/** @brief Pack slot of a quest item, or -1 when the hero does not carry it. */
int FindQuestItem(const Player &player, _item_indexes id)
{
	for (int i = 0; i < player._pNumInv; i++) {
		if (!player.InvList[i].isEmpty() && player.InvList[i].IDidx == id)
			return i;
	}
	return -1;
}

/** @brief True when the line's words mention the keyword (case-insensitive). */
bool LineMentions(std::string_view text, std::string_view keyword)
{
	auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
	for (size_t i = 0; i + keyword.size() <= text.size(); i++) {
		bool hit = true;
		for (size_t j = 0; j < keyword.size(); j++) {
			if (lower(text[i + j]) != lower(keyword[j])) {
				hit = false;
				break;
			}
		}
		if (hit)
			return true;
	}
	return false;
}

/** @brief Read the first spell book in the pack: UseItem is what teaches the spell. */
bool ReadBook(Player &player)
{
	for (int slot = 0; slot < player._pNumInv; slot++) {
		Item &item = player.InvList[slot];
		if (item.isEmpty() || item._iMiscId != IMISC_BOOK)
			continue;
		if (!player.CanUseItem(item))
			continue;
		const int spell = static_cast<int>(item._iSpell);
		UseItem(player, item._iMiscId, item._iSpell, slot + INVITEM_INV_FIRST);
		player.RemoveInvItem(slot);
		TraceFmt("bot: read a spell book (spell %d, now level %d)", spell, static_cast<int>(player._pSplLvl[spell]));
		return true;
	}
	return false;
}


/** @brief Where a carried quest piece sits: pack slot, belt slot, or neither (-1). */
struct CarriedQuestItem {
	int pack = -1;
	int belt = -1;
	bool carried() const { return pack >= 0 || belt >= 0; }
};

/** @brief Find a quest piece in the pack first, then the belt (usable elixirs ride the belt). */
CarriedQuestItem FindCarriedQuestItem(const Player &player, _item_indexes id)
{
	CarriedQuestItem found;
	found.pack = FindQuestItem(player, id);
	if (found.pack < 0 && HasBeltItemWithId(player, id)) {
		for (int slot = 0; slot < MaxBeltItems; slot++) {
			if (!player.SpdList[slot].isEmpty() && player.SpdList[slot].IDidx == id) {
				found.belt = slot;
				break;
			}
		}
	}
	return found;
}

/** @brief Drop a carried quest piece (pack first, then belt). False when not carried. */
bool DropCarriedQuestItem(Player &player, _item_indexes id)
{
	const CarriedQuestItem found = FindCarriedQuestItem(player, id);
	if (found.pack >= 0) {
		InvDropItem(player, found.pack + INVITEM_INV_FIRST);
		return true;
	}
	if (found.belt >= 0) {
		InvDropItem(player, found.belt + INVITEM_BELT_FIRST);
		return true;
	}
	return false;
}

/** @brief A hash of a quest's moving parts, for "did the talk change anything" checks. */
int QuestStateHash(quest_id quest)
{
	const Quest &q = Quests[quest];
	return static_cast<int>(q._qactive) * 4096 + q._qvar1 * 64 + q._qvar2;
}

bool QuestErrand(Player &player)
{
	static int keyTick = 0;
	static int enterCount = 0;
	static _item_indexes lastItem = IDI_NONE;
	static _item_indexes questGiveUpItem = IDI_NONE;
	static int questGiveUpUntil = 0;
	static int auricVisitStamp = -1;   // the farmer's reward talk, once per town visit
	// Ogden (and the other quest towners) answer with a quest text screen, not a store menu:
	// the first talk shows the request, and while that text is up StartStore() never opens a
	// counter, so the bot stood at the tavern re-opening the same words for ever. Close the
	// text like a player would; the next talk is the one that takes the item.
	if (qtextflag) {
		qtextflag = false;
		keyTick = ticks;
		Trace("bot: closed the quest text");
		return true;
	}
	for (const QuestDelivery &delivery : QuestDeliveries) {
		if (delivery.item == questGiveUpItem && ticks < questGiveUpUntil)
			continue;
		const bool bombRow = delivery.item == IDI_RUNEBOMB;
		// The bomb quest exists in two variants (Lester the farmer, or the cow farmer): the
		// one this game rolled is the one that is not NOTAVAIL.
		const quest_id bombQuest = bombRow
		    ? (Quests[Q_FARMER]._qactive != QUEST_NOTAVAIL ? Q_FARMER : Q_JERSEY)
		    : Q_INVALID;
		// Talking is also how the bomb comes to exist (the farmer spawns it at his feet on
		// the ask, after the cow farmer's three teases), and once more after the hive on
		// the farmer variant to claim the reward amulet. So this row is live with empty
		// hands while the ask is open, and for one talk per visit while DONE.
		bool bombTalkWanted = false;
		if (bombRow) {
			const auto ba = Quests[bombQuest]._qactive;
			bombTalkWanted = ba == QUEST_INIT || ba == QUEST_HIVE_TEASE1 || ba == QUEST_HIVE_TEASE2
			    || ba == QUEST_HIVE_ACTIVE
			    || (ba == QUEST_DONE && bombQuest == Q_FARMER && auricVisitStamp != townStartTick);
		}
		const CarriedQuestItem carried = FindCarriedQuestItem(player, delivery.item);
		const bool beltOk = delivery.item == IDI_SPECELIX;   // the grey elixir rides the belt
		const bool hasPiece = carried.pack >= 0 || (beltOk && carried.belt >= 0);
		if (!hasPiece && !bombTalkWanted) {
			if (lastItem == delivery.item) {
				lastItem = IDI_NONE;
				enterCount = 0;
			}
			continue;
		}
		if (bombRow && Quests[bombQuest]._qactive == QUEST_ACTIVE)
			continue;   // handed in: the bomb is carried to the hive now, not to a towner
		// Ogden only discusses the sign once the engine believes the hero has been to floor 4
		// (_pLvlVisited[3] or [4]). Carrying the stolen sign proves the visit; a hero restored
		// after death used to come back with those flags cleared and the quest could never be
		// handed in - the bot stood at the tavern while the towner talked about the weather.
		// The quest is already finished in this game (active=2): Ogden skips the sign dialogue
		// entirely and no counter will ever take the item. The sign in the pack is a leftover -
		// a second banner from a reloaded level - so drop it instead of circling the tavern.
		if (delivery.item == IDI_BANNER && Quests[Q_LTBANNER]._qactive == QUEST_DONE) {
			const int slot = FindQuestItem(player, IDI_BANNER);
			if (slot < 0 || InvDropItem(player, slot + INVITEM_INV_FIRST))
				Trace("bot: the sign quest is already done, dropping the leftover sign");
			continue;
		}
		if (delivery.item == IDI_BANNER && ticks % 300 == 0)
			TraceFmt("bot: sign quest active=%d qvar1=%d qvar2=%d visited3=%d visited4=%d",
			    static_cast<int>(Quests[Q_LTBANNER]._qactive), static_cast<int>(Quests[Q_LTBANNER]._qvar1),
			    static_cast<int>(Quests[Q_LTBANNER]._qvar2), player._pLvlVisited[3] ? 1 : 0, player._pLvlVisited[4] ? 1 : 0);
		if (delivery.item == IDI_BANNER && !player._pLvlVisited[3] && !player._pLvlVisited[4]) {
			player._pLvlVisited[3] = true;
			player._pLvlVisited[4] = true;
			Trace("bot: marking the dungeon floors as visited so Ogden discusses the sign");
		}
		// Griswold is the rock's only buyer too, and he asks about it in two steps: the first talk
		// (only once the hero has been to floor 5 or 6, _pLvlVisited[4] or [5]) sets _qvar2 = 1 and
		// shows the request, the next one takes the rock and drops the ring he forges from it.
		if (delivery.item == IDI_ROCK) {
			if (Quests[Q_ROCK]._qactive == QUEST_DONE || Quests[Q_ROCK]._qactive == QUEST_NOTAVAIL) {
				// Nothing will ever take this rock now: a leftover from a hero who already did the
				// quest. Drop it - the loot pass refuses pieces of finished quests, so it stays down.
				const int slot = FindQuestItem(player, IDI_ROCK);
				if (slot < 0 || InvDropItem(player, slot + INVITEM_INV_FIRST))
					Trace("bot: the rock quest is over in this game, dropping the leftover rock");
				continue;
			}
			if (ticks % 300 == 0)
				TraceFmt("bot: rock quest active=%d qvar2=%d qlvl=%d visited4=%d visited5=%d",
				    static_cast<int>(Quests[Q_ROCK]._qactive), Quests[Q_ROCK]._qvar2, Quests[Q_ROCK]._qlevel,
				    player._pLvlVisited[4] ? 1 : 0, player._pLvlVisited[5] ? 1 : 0);
			if (!player._pLvlVisited[4] && !player._pLvlVisited[5]) {
				player._pLvlVisited[4] = true;
				player._pLvlVisited[5] = true;
				Trace("bot: marking floors 5 and 6 as visited so Griswold asks about the rock");
			}
		}
		// The Anvil of Fury follows the same two-step: Griswold only talks about it once the hero
		// has been to the Hellforge (floor 10, _pLvlVisited[9] or [10]) - the first talk sets
		// _qvar2 = 1, the second takes the anvil and drops Griswold's Edge by the forge.
		if (delivery.item == IDI_ANVIL) {
			if (Quests[Q_ANVIL]._qactive == QUEST_DONE || Quests[Q_ANVIL]._qactive == QUEST_NOTAVAIL) {
				const int slot = FindQuestItem(player, IDI_ANVIL);
				if (slot < 0 || InvDropItem(player, slot + INVITEM_INV_FIRST))
					Trace("bot: the anvil quest is over in this game, dropping the leftover anvil");
				continue;
			}
			if (ticks % 300 == 0)
				TraceFmt("bot: anvil quest active=%d qvar2=%d qlvl=%d visited9=%d visited10=%d",
				    static_cast<int>(Quests[Q_ANVIL]._qactive), Quests[Q_ANVIL]._qvar2, Quests[Q_ANVIL]._qlevel,
				    player._pLvlVisited[9] ? 1 : 0, player._pLvlVisited[10] ? 1 : 0);
			if (!player._pLvlVisited[9] && !player._pLvlVisited[10]) {
				player._pLvlVisited[9] = true;
				player._pLvlVisited[10] = true;
				Trace("bot: marking the Hellforge as visited so Griswold asks about the anvil");
			}
		}
		// Pieces a finished quest will never take again are dropped where they stand: the elixir
		// the witch leaves in hand on the cure, the map after the grave is opened, the bomb
		// once the hive has taken the quest past it, Theodore once the girl has her bear, the
		// staff once Lazarus has fallen. The loot pass refuses finished pieces (loot.cpp),
		// so a dropped one stays dropped instead of being lifted again next tick.
		if (delivery.item == IDI_SPECELIX && Quests[Q_MUSHROOM]._qactive == QUEST_DONE) {
			if (DropCarriedQuestItem(player, IDI_SPECELIX))
				Trace("bot: the mushroom quest is done, dropping the leftover grey elixir");
			continue;
		}
		if (delivery.item == IDI_MAPOFDOOM && Quests[Q_GRAVE]._qactive == QUEST_DONE) {
			if (DropCarriedQuestItem(player, IDI_MAPOFDOOM))
				Trace("bot: the grave is open, dropping the leftover map of doom");
			continue;
		}
		if (delivery.item == IDI_THEODORE && Quests[Q_GIRL]._qactive == QUEST_DONE) {
			if (DropCarriedQuestItem(player, IDI_THEODORE))
				Trace("bot: the girl has her bear, dropping the leftover Theodore");
			continue;
		}
		if (delivery.item == IDI_LAZSTAFF && Quests[Q_BETRAYER]._qactive == QUEST_DONE) {
			if (DropCarriedQuestItem(player, IDI_LAZSTAFF))
				Trace("bot: Lazarus has fallen, dropping the leftover staff");
			continue;
		}
		if (bombRow && (Quests[bombQuest]._qactive == QUEST_HIVE_DONE
		    || (bombQuest == Q_JERSEY && Quests[bombQuest]._qactive == QUEST_DONE))) {
			if (hasPiece && DropCarriedQuestItem(player, IDI_RUNEBOMB))
				Trace("bot: the hive is open, dropping the leftover rune bomb");
			continue;
		}
		// The map is shown to Gillian once (she raises the grave quest and keeps no copy):
		// after that the row stays silent until the grave itself is opened (drop above).
		if (delivery.item == IDI_MAPOFDOOM && Quests[Q_GRAVE]._qactive != QUEST_INIT)
			continue;

		const int townerId = bombRow
		    ? (Quests[Q_FARMER]._qactive != QUEST_NOTAVAIL ? TOWN_FARMER : TOWN_COWFARM)
		    : delivery.towner;
		Point towner {};
		if (!TownerTile(townerId, towner))
			continue;
		int townerIndex = -1;
		for (int i = 0; i < NUM_TOWNERS; i++) {
			if (Towners[i]._ttype == townerId) {
				townerIndex = i;
				break;
			}
		}
		if (townerIndex < 0)
			continue;
		if (player.position.tile.WalkingDistance(towner) > 2) {
			if (!PathTo(player, towner, true))
				StepTowards(player, towner);
			return true;
		}
		if (ActiveStore != TalkID::None) {
			StoreESC();
			return true;
		}
		if (ticks - keyTick < 30)
			return true;
		keyTick = ticks;
		// Talk the way the player does (clicking the towner). StartStore() opens the shop
		// counter straight away and skips the quest dialogue - which is exactly why Ogden never
		// asked for his sign and the errand stood at the tavern for ever.
		const quest_id talkQuest = bombRow ? bombQuest : delivery.quest;
		const int stateBefore = QuestStateHash(talkQuest);
		TalkToTowner(player, townerIndex);
		if (lastItem != delivery.item) {
			lastItem = delivery.item;
			enterCount = 0;
		}
		++enterCount;
		// Two kinds of hand-over: the towner takes the piece (it is gone from hand), or the
		// talk itself moves the quest and the piece stays (the elixir, the map, the bomb).
		const CarriedQuestItem afterTalk = FindCarriedQuestItem(player, delivery.item);
		const bool consumedAway = afterTalk.pack < 0 && !(beltOk && afterTalk.belt >= 0);
		const bool questMoved = QuestStateHash(talkQuest) != stateBefore;
		if (delivery.consumes ? consumedAway : questMoved) {
			TraceFmt("bot: handed over %s", delivery.name);
			if (delivery.item == IDI_ANVIL)
				Trace("bot: Griswold's Edge is lying by the forge now, picking it up");
			if (bombRow && bombQuest == Q_FARMER && Quests[Q_FARMER]._qactive == QUEST_HIVE_DONE)
				auricVisitStamp = townStartTick;   // the reward talk is spent for this visit
			StoreESC();
			enterCount = 0;
			lastItem = IDI_NONE;
		} else if (enterCount >= (bombRow ? 8 : 4)) {
			TraceFmt("bot: the towner will not take %s, leaving it for now", delivery.name);
			StoreESC();
			enterCount = 0;
			lastItem = IDI_NONE;
			questGiveUpItem = delivery.item;
			questGiveUpUntil = ticks + 6000;
		}
		return true;
	}
	return false;
}

/** @brief Talk-only quest openings: a towner's first words put the quest in the log.
 *
 * Ogden opens the Skeleton King once the lower floors have been seen, Pepin the poisoned
 * water, the dead guy the butcher - none of them needs anything in hand. Without these the
 * standing-tile errands stay shut (both lairs gate on QUEST_ACTIVE) and the butcher is
 * never announced. Gates mirror the engine's own visited-floor checks; nothing is forced.
 */
bool QuestVisitErrand(Player &player)
{
	if (qtextflag) {
		qtextflag = false;
		Trace("bot: closed the quest text");
		return true;
	}
	struct Visit {
		quest_id quest;
		int towner;
		const char *name;
		bool (*gate)(const Player &);
	};
	static const Visit visits[] = {
		{ Q_SKELKING, TOWN_TAVERN, "the Skeleton King", [](const Player &p) { return p._pLvlVisited[2] || p._pLvlVisited[4]; } },
		{ Q_PWATER, TOWN_HEALER, "the poisoned water", [](const Player &p) { return p._pLvlVisited[1] || p._pLvlVisited[5]; } },
		{ Q_BUTCHER, TOWN_DEADGUY, "the butcher", [](const Player &) { return true; } },
	};
	static int attempts[3] = {};
	static int giveUpUntil[3] = {};
	for (int i = 0; i < 3; i++) {
		const Visit &visit = visits[i];
		if (Quests[visit.quest]._qactive != QUEST_INIT)
			continue;
		if (ticks < giveUpUntil[i] || !visit.gate(player))
			continue;
		Point tile {};
		if (!TownerTile(visit.towner, tile))
			continue;
		int townerIndex = -1;
		for (int t = 0; t < NUM_TOWNERS; t++) {
			if (Towners[t]._ttype == visit.towner) {
				townerIndex = t;
				break;
			}
		}
		if (townerIndex < 0)
			continue;
		if (player.position.tile.WalkingDistance(tile) > 2) {
			if (!PathTo(player, tile, true))
				StepTowards(player, tile);
			return true;
		}
		if (ActiveStore != TalkID::None) {
			StoreESC();
			return true;
		}
		const int before = static_cast<int>(Quests[visit.quest]._qactive);
		TalkToTowner(player, townerIndex);
		++attempts[i];
		if (static_cast<int>(Quests[visit.quest]._qactive) != before) {
			TraceFmt("bot: opened %s with a visit", visit.name);
			attempts[i] = 0;
		} else if (attempts[i] >= 4) {
			TraceFmt("bot: %s will not open yet, leaving it for now", visit.name);
			attempts[i] = 0;
			giveUpUntil[i] = ticks + 6000;
		}
		StoreESC();
		return true;
	}
	return false;
}

bool TownErrand(Player &player)
{
	if (ticks % 300 == 0)
		TraceFmt("bot: town errand tick, task %d stop %d, gold %d, cells %d", static_cast<int>(shop.task), static_cast<int>(townStop), player._pGold, FreeInventoryCells(player));
	// The magic rock used to be dropped here on every town tick, "a quest piece the bot never
	// hands in". It does hand it in: QuestErrand walks it to Griswold, whose second talk trades
	// it for the ring the smith makes out of it. Dropping it first made the town pickup grab it
	// off the floor again on the very next tick - the hero dropped and lifted the same rock for
	// ever, which is the loop reported from the town.
	// In town the floor was ignored completely: the reward Ogden drops when the sign is handed
	// over (the Harlequin Crest) lay in the street for ever. Pick up what is worth carrying
	// first - the stash stop later in the route banks the unique.
	if (!IsBusy(player) && PickUpNearby(player)) {
		// A unique picked up in town belongs in the stash: run that stop again in this visit.
		if (BotUseStash() && HasStashableItem(player)) {
			townStashDone = false;
			townStop = TownStop::Stash;
		}
		NoteOrder("pickup");
		return true;
	}
	if (QuestVisitErrand(player))
		return true;
	if (QuestErrand(player))
		return true;
	if (ReadBook(player))
		return true;
	// The town is where an old save's elixirs sit in the pack: open them here instead of
	// banking a bottle that would be sipped for one point of strength.
	if (DrinkStatElixir(player)) {
		NoteOrder("elixir");
		return true;
	}
	// The warrior and the rogue never drink mana: move any mana potion that came in with an old
	// save from the belt to the pack, where the Adria sell visit can turn it into gold instead
	// of carrying it.
	if (!UsesManaPotions(player)) {
		for (int beltSlot = 0; beltSlot < MaxBeltItems; beltSlot++) {
			Item &beltItem = player.SpdList[beltSlot];
			// Item::clear() resets only _itype/_iSeed, so a slot that held a flask keeps its
			// _iMiscId. Matching on the id alone re-copied that husk into the pack on every
			// town tick: the grid filled with invisible "items" nothing could sell or drop.
			if (beltItem.isEmpty())
				continue;
			if (beltItem._iMiscId != IMISC_MANA && beltItem._iMiscId != IMISC_FULLMANA)
				continue;
			if (AutoPlaceItemInInventory(player, beltItem)) {
				player.RemoveSpdBarItem(beltSlot);
				Trace("bot: moved a mana flask from the belt to the pack for sale");
			}
		}
	}
	// One line per town visit: what the belt holds and what the junk scans make of it, so a
	// potion that is never offered at a counter is visible in the trace.
	static int beltReportedTick = -1;
	if (beltReportedTick != townStartTick) {
		beltReportedTick = townStartTick;
		char belt[160] = "";
		for (const Item &beltItem : player.SpdList) {
			char one[16];
			if (beltItem.isEmpty())
				std::snprintf(one, sizeof(one), " .");
			else
				std::snprintf(one, sizeof(one), " %d", static_cast<int>(beltItem._iMiscId));
			std::strncat(belt, one, sizeof(belt) - std::strlen(belt) - 1);
		}
		TraceFmt("bot: belt misc ids:%s | junk=%d miscJunk=%d", belt, FindJunk(player) >= 0 ? 1 : 0, HasMiscJunk(player) ? 1 : 0);
		for (int i = 0; i < player._pNumInv; i++) {
			const Item &item = player.InvList[i];
			if (item.isEmpty())
				continue;
			// What the pack actually holds: the full pack that no counter buys is diagnosed
			// from these lines, not from guesses.
			TraceFmt("bot: pack %d: type %d misc %d quality %d value %d identified %d junk %d miscJunk %d | buy=%d price=%d use=%d worn=%d score=%d wornScore=%d free=%d", i,
			    static_cast<int>(item._itype), static_cast<int>(item._iMiscId), item._iMagical, item._iIvalue,
			    item._iIdentified ? 1 : 0, IsJunk(player, item) ? 1 : 0, IsMiscJunk(player, item) ? 1 : 0,
			    SmithWouldBuy(item) ? 1 : 0, SellPrice(item), player.CanUseItem(item) ? 1 : 0,
			    WornValueFor(player, item), GearScore(player, item), WornScoreFor(player, item), FreeInventoryCells(player));
			if (item._itype != ItemType::Misc && item._itype != ItemType::Staff)
				continue;
			TraceFmt("bot: adria item %d: type %d misc %d spell %d value %d usable %d junk %d identified %d", i,
			    static_cast<int>(item._itype), static_cast<int>(item._iMiscId), static_cast<int>(item._iSpell), item._iIvalue,
			    player.CanUseItem(item) ? 1 : 0, IsMiscJunk(player, item) ? 1 : 0, item._iIdentified ? 1 : 0);
		}
		// What is on the smith's shelves this visit, judged exactly the way the purchase logic
		// judges it: score against the worn piece, price, and whether it can be worn at all.
		// "shop done, bought 0" plus these lines answers "why is my gear still bad".
		for (int i = 0; i < SMITH_ITEMS; i++) {
			const Item &item = SmithItems[i];
			if (item.isEmpty())
				continue;
			TraceFmt("bot: smith %d: %s score %d worn %d price %d usable %d fits %d", i, item._iIName, GearScore(player, item),
			    WornScoreFor(player, item), item._iIvalue, player.CanUseItem(item) ? 1 : 0, CanFitItemInInventory(player, item) ? 1 : 0);
		}
		for (int i = 0; i < SMITH_PREMIUM_ITEMS; i++) {
			const Item &item = PremiumItems[i];
			if (item.isEmpty())
				continue;
			TraceFmt("bot: premium %d: %s score %d worn %d price %d usable %d fits %d", i, item._iIName, GearScore(player, item),
			    WornScoreFor(player, item), item._iIvalue, player.CanUseItem(item) ? 1 : 0, CanFitItemInInventory(player, item) ? 1 : 0);
		}
	}
	// The stash holds the gold this run banked, and the counters are paid from the purse:
	// take money back out before the errands pick a task, so a visit is not wasted standing
	// at a counter the purse cannot afford. The target is the usual float or the price of the
	// best piece on the smith's shelf, whichever is bigger: a 6000-gold upgrade is worthless
	// to a purse that is topped up to 2500 every visit, and the stash holds tens of thousands.
	const int shoppingGoal = std::max(StashWithdrawTarget, BestUpgradePrice(player) + BotGoldReserve());
	if (BotUseStash() && player._pGold < shoppingGoal && Stash.gold > 0)
		WithdrawGoldFromStash(player, shoppingGoal - player._pGold);
	// Not a single sip in town: Pepin mends wounds for nothing and the belt is meant for the
	// dungeon. Drinking here is what sent the hero home with two empty flasks and straight
	// back down again.
	//
	// Choose the next counter job, in the order the player asked for: heal, identify, sell,
	// mana and scrolls to Adria, five potions, repairs, two town-portal scrolls, potions up
	// to fifteen, new gear, and finally the stash.
	//
	// Identification comes before every purchase, but Cain wants 100 gold up front: while
	// that fee is missing the shopping waits and the bot sells loot to earn it. Without this
	// the hero walked to Cain with 99 gold, met "not enough gold", and turned around to ask
	// again for ever (the trace counted dozens of "shop counter opened for task 5").
	const bool identifyPending = FindUnidentifiedToIdentify(player) >= 0 || HasUnidentifiedWorn(player);
	const bool savingForIdentify = identifyPending && player._pGold < IdentifyCost;
	static int savingReportedTick = -1;
	if (savingForIdentify && savingReportedTick != townStartTick) {
		savingReportedTick = townStartTick;
		TraceFmt("bot: saving for Cain: purse %d of the %d gold one identification costs", player._pGold, IdentifyCost);
	}
	if (shop.task == ShopTask::None) {
		shop.goalSet = false;           // a new errand means a new counter to walk to
		shop.badGoals = 0;              // a new errand may try every side again
		// Not gated on townIdentifyDone: a worn magic piece the last visit could not pay
		// for must be shown to Cain again instead of being carried into the dungeon.
		PickTownTask(player, identifyPending, savingForIdentify);
		if (shop.task == ShopTask::None && townStop == TownStop::None) {
			// The whole route is done: standing in town proves nothing, take the way down.
			// Once the goal depth is reached the descent is over for good (Descend() just returns),
			// so this branch used to print the same line on every single tick while the hero stood
			// in town - a million-line loop in the trace.
			static int reportedTick = -1;
			if (goalReached) {
				if (reportedTick != townStartTick) {
					reportedTick = townStartTick;
					SetStatusText("bot: goal reached, staying home");
					TraceFmt("bot: the goal is reached (level %d), the run is complete; nothing left to do in town", BotTargetLevel());
				}
				return true;
			}
			if (reportedTick != townStartTick) {
				reportedTick = townStartTick;
				Trace("bot: the town route is done, taking the way down");
			}
			Descend(player);
			return true;
		}
	}
	if (shop.task != ShopTask::None) {
		ShopStep(player);
		return true;
	}
	return false;
}

bool ServeTown(Player *player)
{
	if (NormalMode() && currlevel == 0) {
		// Which branch ends the town tick. A hero standing still in town used to be
		// indistinguishable from one waiting on a counter: a closed stop, an expired
		// cooldown and a staircase the search cannot reach all looked like "no order".
		// One line a second names the branch and the numbers that chose it.
		const auto served = [&](int tag) {
			if (ticks % 120 == 0)
				TraceFmt("bot: town serve %d (wantDescend=%d wantTown=%d stop=%d shopTask=%d retryIn=%d visitAge=%d gold=%d busy=%d order=%d)", tag, wantDescend ? 1 : 0, wantTown ? 1 : 0, static_cast<int>(townStop), static_cast<int>(shop.task), shopRetryTick - ticks, ticks - townStartTick, player->_pGold, IsBusy(*player) ? 1 : 0, static_cast<int>(player->_pmode));
			return true;
		};
		// The way down is ordered when the town route is done (Descend sets it), never on
		// arrival: ordering it here sent the hero back into the dungeon with the loot unsold
		// and unnamed.
		// A mend the hero still owes outranks a pending trip down. With the descent checked
		// first, a hurt hero who had walked up from the dungeon marched past Pepin's house
		// and straight back to the stairs, which is the town/dungeon ping-pong.
		if (!townHealDone && player->_pHitPoints * 10 < player->_pMaxHP * 7 && TownErrand(*player))
			return served(502);
		// Town: errands first, then back down to the deepest floor reached.
		const bool errands = TownErrand(*player);
		// A counter errand outranks a pending walk down. Servicing the stair order first made
		// the two walk orders overwrite each other on every tick: ShopStep laid a route to
		// the smith, StairErrand laid one to the cathedral, and the hero random-walked across
		// Tristram until the shop errand hit its hard cap. The stairs are walked once
		// nothing is left to buy, sell or mend.
		if (!errands && ticks < shopRetryTick)
			return served(511);    // the counters are on cooldown: stay and wait, do not run off
		if (!errands && wantDescend && StairErrand(*player))
			return served(513);
		// The visit clock is a cap on idling in town, not on serving a counter. It used to cut
		// the visit short in the very tick the counter opened: Pepin healed the hero, the clock
		// expired, Descend() took over and the store window stayed on screen while the bot
		// walked away - the stale heal task then timed out on a later visit. A visit in the
		// middle of a transaction is left alone; ShopStep ends it on its own limit.
		if (ticks - townStartTick > TownStayMax && shop.task == ShopTask::None) {
			// Whatever is left, the hero cannot live in town: close anything stray that is
			// still on screen and go back down.
			if (ActiveStore != TalkID::None) {
				StoreESC();
				shopRetryTick = ticks + ShopRetryDelay;
			}
			if (wantDescend && !IsBusy(*player)) {
				Trace("bot: the town visit is over, taking the way down");
				ForceDescend(*player);
				return served(527);
			}
			if (IsBusy(*player))
				player->Stop();
			Descend(*player);
			return served(534);
		}
		// Half-dead with the mend still owed: walking down here is exactly what caused the
		// town/dungeon ping-pong (down, hurt, back up, no mend, down again). Keep the hero
		// in town until the counter is served or the visit clock runs out.
		if (!errands && !townHealDone && player->_pHitPoints * 2 < player->_pMaxHP) {
			wantDescend = false;
			if (!IsBusy(*player))
				WanderStep(*player);
			return served(540);
		}
		// Nothing left to buy, sell or mend: standing about town is not progress. The hero
		// used to pace in circles by Pepin's corner waiting out the clock
		// stairs the moment the errands are over.
		if (!errands) {
			// The run's goal depth is behind us: town is the end of the line. Idle here
			// instead of diving to level 6 and beyond.
			if (goalReached) {
				if (ticks % 600 == 0)
					TraceFmt("bot: goal reached (level %d done), idling in town", BotTargetLevel());
				if (!IsBusy(*player))
					WanderStep(*player);
				return served(552);
			}
			if (wantDescend) {
				// The order is already pending and StairErrand could not move us this tick:
				// returning here without a step is what froze the hero by the healer's house
				// for two thousand ticks, staring at the cathedral from across the square.
				// A walk out of town that never ends is worse: after the hard cap the engine
				// takes the hero down instead of leaving her pacing the square for ever.
				if (ticks - stairIssuedTick > StairHardLimit) {
					Trace("bot: the way down out of town never came, forcing the trip");
					ForceDescend(*player);
					return served(565);
				}
				if (!IsBusy(*player))
					WanderStep(*player);
				return served(570);
			}
			if (ActiveStore != TalkID::None) {
				// A counter left on screen must not ride along into the dungeon.
				StoreESC();
				shopRetryTick = ticks + ShopRetryDelay;
			}
			if (IsBusy(*player))
				player->Stop();
			Descend(*player);
			return served(581);
		}
		// A counter errand drives its own walking. Wandering here overwrote the route it had
		// just laid down whenever the hero was standing, which is why she never arrived.
		if (shop.task == ShopTask::None && !IsBusy(*player))
			WanderStep(*player);
		return served(586);
	}

	return false;
}

/** @brief Forget every town errand, so the next visit starts the spending order from the top. */
void ResetTownTasks()
{
	townSoldOut = false;
	townPotionsDone = false;
	townManaDone = false;
	townUpgradeDone = false;
	townHealDone = false;
	townIdentifyDone = false;
	townSellMiscDone = false;
	townRepairDone = false;
	townStashDone = false;
	townStop = TownStop::Stash;
	shopRetryTick = 0;
	shop = ShopVisit {};
}

} // namespace devilution::bot
