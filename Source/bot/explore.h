/**
 * @file bot/explore.h
 *
 * The memory of the floor: which tiles the hero has walked, and which ones turned out to be
 * walled off. Exploration, routing and the end-of-floor check all ask these questions.
 */
#pragma once

#include <array>
#include <cstdint>

#include "engine/point.hpp"
#include "levels/gendung.h"
#include "player.h"

namespace devilution::bot {

extern std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap;
extern std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap;

bool IsVisited(Point position);
void MarkVisited(Point position);
bool IsBlocked(Point position);
void MarkBlocked(Point position);
void MarkBlockedRegion(Point seed);
int VisitedTiles();

/** @brief Next tile worth walking to, false when the floor has none left. */
bool FindExplorationTarget(const Player &player, Point from, Point &target);

} // namespace devilution::bot
