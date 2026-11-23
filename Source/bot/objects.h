/**
 * @file bot/objects.h
 *
 * What is worth opening, smashing or picking off the floor, and the one call that does it.
 */
#pragma once

#include "engine/point.hpp"
#include "objects.h"
#include "player.h"

namespace devilution::bot {

bool GetBarrelIndex(Point position, int &objectIndex);
bool SmashBarrel(Player &player, Point position, int objectIndex);
bool IsLootableObject(const Object &object);

/** @brief Objects written off for the run (no reaction after several tries). */
int DeadObjectCount();
bool FindLootableObject(const Player &player, int maxDistance, Point &objectPos, Point &standOn);
bool FindBarrelToSmash(const Player &player, int maxDistance, Point &barrel);
bool HasWorkLeft(const Player &player);
/** @brief Loot still lying on this floor: a pile, a chest, a bookcase, a barrel. */
bool LootWorkLeft(const Player &player);
/** @brief Untouched containers and standing barrels the sweep still counts as work. */
int RemainingObjectWork();
/** @brief One line per reason plus every leftover named, for a floor declared clean. */
void TraceLootAudit(const Player &player);
bool OperateNearbyObject(Player &player);

/** @brief What the loot queue is about to work on: the kind never orders the queue, the walk does. */
enum class LootKind {
	None,
	Item,
	Object,
	Barrel,
};

struct LootTarget {
	LootKind kind = LootKind::None;
	int index = -1;      ///< pile index for LootKind::Item
	int distance = 0;    ///< tiles of walking the job costs, as ReachDistance() measures it
	Point at {};
	Point stand {};
};

/** @brief Work the cheapest job on the floor: nearest pile, container or barrel, whatever it is. */
int LootStep(Player &player);

extern Point containerIgnored;
extern int containerIgnoreUntil;
extern Point operateAttempted;
extern int operateAttempts;
constexpr int OperateAttemptLimit = 3;

} // namespace devilution::bot
