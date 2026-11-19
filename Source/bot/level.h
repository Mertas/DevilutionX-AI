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

} // namespace devilution::bot
