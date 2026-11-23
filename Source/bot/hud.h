/**
 * @file bot/hud.h
 *
 * The floor at a glance: monsters left, loot on the ground, everything else worth walking to,
 * and where the quests of this level stand. Drawn in the top-right corner while the bot plays.
 */
#pragma once

#include "engine/surface.hpp"

namespace devilution::bot {

/** @brief Three counters (monsters, loot, misc) and the quest list for the current level. */
void DrawFloorHud(const Surface &out);

} // namespace devilution::bot
