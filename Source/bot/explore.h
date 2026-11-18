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

namespace devilution::bot {

extern std::array<uint8_t, MAXDUNX * MAXDUNY> visitedMap;
extern std::array<uint8_t, MAXDUNX * MAXDUNY> blockedMap;

bool IsVisited(Point position);
void MarkVisited(Point position);
bool IsBlocked(Point position);
void MarkBlocked(Point position);
void MarkBlockedRegion(Point seed);
int VisitedTiles();

} // namespace devilution::bot
