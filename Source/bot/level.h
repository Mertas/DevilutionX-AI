/**
 * @file bot/level.h
 *
 * Level transitions and the checkpoint save.
 */
#pragma once

#include <cstdint>

#include "player.h"

namespace devilution::bot {

bool SafeToSave(const Player &player);
void Autosave(bool force = false);

/** @brief Nearest staircase of the given kind; false when the floor has none. */
bool FindStair(const Player &player, const int *messages, int count, Point &result);

void GoTown(Player &player, const char *why);
bool CheckPendingLevelChange(Player *player);
void StartFreshGame(Player &player);
void SettleForLevelChange(Player &player);
void FinishFloor(Player *player, bool almostDone);
void HandleLevelChange(Player *player, Point self);

bool OpenTownPortal(Player &player);

/** @brief Ticks during which a just-ordered town-portal cast must not be interrupted. */
extern int portalCastUntil;

/** @brief Walk to Snotspill and talk to him (Ogden's sign quest gate), true when it acted. */
bool QuestFloorErrand(Player &player, Point self);

/** @brief True when the Chamber of Bone has already been entered in this run. */
/**
 * @brief Is a quest of this floor still waiting for the hero?
 *
 * The quest pass runs last and it must know when there is nothing left to wait for, otherwise a
 * finished floor keeps the hero standing at the stairs until the cap expires.
 */
bool QuestWorkLeft();

bool ChamberVisited();

/** @brief Forget the chamber visit (a brand-new game starts from scratch). */
void ResetChamberVisited();

/** @brief Remember that the Chamber of Bone has been visited (no second entry this run). */
void MarkChamberVisited();

/** @brief Walk into (and back out of) the Chamber of Bone when its quest is open. */
bool ChamberOfBoneErrand(Player &player, Point self);

} // namespace devilution::bot
