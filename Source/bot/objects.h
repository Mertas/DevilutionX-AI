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
bool OperateNearbyObject(Player &player);

extern Point containerIgnored;
extern int containerIgnoreUntil;
extern Point operateAttempted;
extern int operateAttempts;
constexpr int OperateAttemptLimit = 3;

} // namespace devilution::bot
