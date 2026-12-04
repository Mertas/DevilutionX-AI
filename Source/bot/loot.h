/**
 * @file bot/loot.h
 *
 * What a piece of loot is worth: to the purse and to the hero.
 */
#pragma once

#include "items.h"
#include "player.h"

namespace devilution::bot {

/** @brief Scrolls of town portal in the pack and on the belt. */
int CountPortalScrolls(const Player &player);

/** @brief True when the bot should sell the item instead of carrying it. */
bool IsJunk(const Player &player, const Item &item);

/** @brief True for pack items Adria buys that this hero has no use for. */
bool IsMiscJunk(const Player &player, const Item &item);

/**
 * @brief True for the heroes who turn mana flasks and staves into gold: the warrior and the
 *        rogue. Both fight with a weapon — steel, or a bow — and never with a spell, so a
 *        flask they never drink and a staff they never raise are luggage, not loot. Keeping
 *        this in one place stops the four rules that care (sell, pick up, belt, wear) from
 *        drifting apart class by class.
 */
bool SellsManaAndStaves(const Player &player);

/** @brief True when the pack holds anything for the Adria sell visit. */
bool HasMiscJunk(const Player &player);

/** @brief True when the item on the floor is worth picking up. */
bool WantsLootItem(const Player &player, const Item &item);

/** @brief True when the hero can take this pile now: wanted, and the pack has a hole for it. */
bool CanTakeLootItem(const Player &player, const Item &item);

/** @brief What the smith actually pays for an item (StartSmithSell's max(_ivalue / 4, 1)). */
int SellPrice(const Item &item);

/** @brief True when the smith would put this item on his buying list at all. */
bool SmithWouldBuy(const Item &item);

/** @brief Slot this item would take on the doll, NUM_INVLOC when it has none. */
inv_body_loc TargetSlotFor(const Player &player, const Item &item);

/** @brief How good a piece is for this hero: damage, AC, resistances, stats, for a warrior. */
int GearScore(const Player &player, const Item &item);

/** @brief Score of the piece worn in the slot this candidate would fill, 0 when empty. */
int WornScoreFor(const Player &player, const Item &candidate);

/** @brief Value of the piece worn in the slot this candidate would fill, -1 when none. */
int WornValueFor(const Player &player, const Item &candidate);

/** @brief Free grid cells in the hero's pack. */
int FreeInventoryCells(const Player &player);

/** @brief Healing flasks carried in the pack (the belt is what the hero drinks from). */
int PackPotionCount(const Player &player);

/** @brief Healing flasks in the pack and on the belt together. */
int CountHealingPotions(const Player &player);

/** @brief Identify scrolls in the pack and on the belt. */
int CountIdentifyScrolls(const Player &player);

/** @brief Pack slot of the first item worth showing to Cain, or -1. */
int FindUnidentifiedToIdentify(const Player &player);

/** @brief True when a worn piece is still unnamed. */
bool HasUnidentifiedWorn(const Player &player);

int FindJunk(const Player &player);
int JunkValue(const Player &player);

/** @brief Price of the best piece in the smith's racks that beats what is worn, -1 when none. */
int BestUpgradePrice(const Player &player);

/** @brief Body slots the hero has nothing on (weapon, armour, helm). */
int MissingGearSlots(const Player &player);

/** @brief True when the candidate beats what is worn in its slot (any usable piece on an empty one). */
bool BetterThanWorn(const Player &player, const Item &candidate);

bool HasUpgrade(const Player &player);
bool HasRepairNeeded(const Player &player);
int FindSupply(const Player &player, bool heal, bool portal);
bool IsUnarmed(const Player &player);

} // namespace devilution::bot

