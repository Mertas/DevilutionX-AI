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

void RestoreHeroFromSave(Player &player);

constexpr uint32_t RestoreSaveSlot = 9;
constexpr uint32_t BackupSaveSlot = 8;

} // namespace devilution::bot
