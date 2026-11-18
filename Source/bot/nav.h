/**
 * @file bot/nav.h
 *
 * The two pathfinding calls the rest of the bot uses. Their implementation still lives in
 * bot.cpp; declaring them here is what lets the shop module be split off.
 */
#pragma once

#include "engine/point.hpp"
#include "player.h"

namespace devilution::bot {

/** @brief Lay a route to @p target; @p endspace allows stopping next to it. */
bool PathTo(Player &player, Point target, bool endspace);

/** @brief True when the pathfinder can reach @p goal from the hero. */
bool ReachableTo(Player &player, Point goal);

} // namespace devilution::bot
