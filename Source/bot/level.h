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

} // namespace devilution::bot
