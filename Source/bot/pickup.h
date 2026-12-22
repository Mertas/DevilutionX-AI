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

/** @brief Grab a wanted pile on or beside the hero's own tile (the Clear pass's en-route pickup). */
bool PickUpUnderfoot(Player &player);

/** @brief Nearest pile worth carrying within @p reach, or -1. */
int FindLootItem(const Player &player, int reach);

/** @brief Pick up exactly this pile (the loot queue already chose it). */
bool PickUpItemIndex(Player &player, int best);

/**
 * @brief Radius in which a monster cancels looting.
 *
 * Narrower once a pile is already being walked to: the old fixed radius aborted the walk whenever a
 * monster stepped inside it, the monster then left, the pile was chosen again - the hero ping-ponged
 * between the monster and the gold. Close enough to hit still interrupts, nothing else does.
 */
int LootInterruptRadius();

/** @brief Nearest wanted pile, without touching the sticky target (a distance probe). */
bool FindBestLoot(const Player &player, Point &at, int reach = PickupReach);

/** @brief True when a unique item is lying within @p reach of the hero. */
bool UniqueLootNear(const Player &player, int reach);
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
