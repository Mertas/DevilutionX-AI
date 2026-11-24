/**
 * @file bot/town.h
 *
 * The town loop: the counters, the order they are visited in, and the errand cursor. The
 * functions that walk it still live in bot.cpp; the type and the cursor are here so they can
 * follow without dragging their state along.
 */
#pragma once

#include "player.h"

namespace devilution::bot {


/** @brief The counters of Tristram, in the order one loop visits them. */
enum class TownStop {
	Stash,      // Gillian: the unique and the gold go away first, freeing the pack
	Smith,      // Griswold: the loot pays for the rest of the visit
	Cain,       // the elder names what the loot turned out to be
	Healer,     // Pepin: wounds, then the healing flasks the purse can afford
	Witch,      // Adria: the last odds and ends, plus the portal scrolls
	None,
};

/** @brief The counter the route is at right now. */
extern TownStop townStop;

/** @brief First errand the current stop still has work for; advances the stop when done. */
void PickTownTask(Player &player, bool identifyPending, bool savingForIdentify);

/** @brief Hand a quest item to the towner who asks for it. */
bool QuestErrand(Player &player);

/** @brief Pack slot of a quest item, or -1 when the hero does not carry it. */
int FindQuestItem(const Player &player, _item_indexes id);

/** @brief Everything the town loop does before the walk down. */
bool TownErrand(Player &player);

/** @brief Read a spell book the hero can use from the pack. */
bool ReadBook(Player &player);

/** @brief Every decision that happens in town: errands, the visit clock, the way down. */
bool ServeTown(Player *player);

constexpr int TownStayMax = 6000;

/** @brief Forget every town errand, so the next visit starts the route from the top. */
void ResetTownTasks();

} // namespace devilution::bot
