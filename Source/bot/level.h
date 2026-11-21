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

/** @brief Save slot of the dressed hero copy written on every autosave. */
constexpr uint32_t ArmedSaveSlot = 7;

/** @brief Nearest staircase of the given kind; false when the floor has none. */
bool FindStair(const Player &player, const int *messages, int count, Point &result);

void GoTown(Player &player, const char *why);
bool CheckPendingLevelChange(Player *player);
void StartFreshGame(Player &player);
void SettleForLevelChange(Player &player);
void FinishFloor(Player *player, bool almostDone);
void HandleLevelChange(Player *player, Point self);

bool OpenTownPortal(Player &player);

/** @brief Walk to Snotspill and talk to him (Ogden's sign quest gate), true when it acted. */
bool QuestFloorErrand(Player &player, Point self);

/** @brief Put the saved hero into a brand new game (play.cmd's "New Game"). */
void RestoreNewGameHero(Player &player);

/** @brief Remember that the Chamber of Bone has been visited (no second entry this run). */
void MarkChamberVisited();

/** @brief Walk into (and back out of) the Chamber of Bone when its quest is open. */
bool ChamberOfBoneErrand(Player &player, Point self);

void RestoreHeroFromSave(Player &player);

// ===== Service saves =====
// The checkpoint copies are hidden bot-*.sv files, not character slots: the hero-select menu
// lists every single_N.sv it can read, so the copies used to show up as extra heroes.

/** @brief Move the engine-written single_N.sv out of the hero slots. */
void HideServiceSave(int slot);
/** @brief Put the hidden copy in place as single_N.sv so the engine can read it. */
bool ShowServiceSave(int slot);
/** @brief Remove the temporary single_N.sv once the engine has read it. */
void DropServiceSaveCopy(int slot);

constexpr uint32_t RestoreSaveSlot = 9;
constexpr uint32_t BackupSaveSlot = 8;

} // namespace devilution::bot
