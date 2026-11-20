/**
 * @file bot/pickup.h
 *
 * Picking loot off the floor: which pile is worth a walk, and what is left on the level.
 */
#pragma once

#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

constexpr int PickupStuckTicks = 80;
constexpr int PickupForgetTicks = 900;
constexpr int PickupReach = 200;

bool PickUpNearby(Player &player, int reach = PickupReach);

/** @brief Nearest wanted pile, without touching the sticky target (a distance probe). */
bool FindBestLoot(const Player &player, Point &at, int reach = PickupReach);
bool LootLeft(const Player &player);
void IgnorePickup(int index, Point at);

extern int pickupTarget;
extern int pickupSince;
extern Point pickupFrom;
extern int pickupIgnored;
extern Point pickupIgnoredAt;
extern int pickupIgnoreUntil;
extern int pickupNoRoomUntil;

} // namespace devilution::bot
