/**
 * @file bot/hud.h
 *
 * The floor at a glance: monsters left, loot on the ground, everything else worth walking to,
 * and where the quests of this level stand. Drawn in the top-right corner while the bot plays.
 */
#pragma once

#include "engine/surface.hpp"
#include "engine/point.hpp"

namespace devilution::bot {

/** @brief Three counters (monsters, loot, misc) and the quest list for the current level. */
void DrawFloorHud(const Surface &out);

/**
 * @brief The two order buttons under the counters: "next level" and "to town".
 *
 * Returns true when the click was on one of them (the order was given or cancelled).
 */
bool HandleFloorHudClick(Point mouse);

} // namespace devilution::bot
