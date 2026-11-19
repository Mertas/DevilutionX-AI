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
/** @brief How often the hero stepped on each tile: the circling detector. */
extern std::array<uint16_t, MAXDUNX * MAXDUNY> tileVisits;

bool IsVisited(Point position);
void MarkVisited(Point position);
bool IsBlocked(Point position);
void MarkBlocked(Point position);
void MarkBlockedRegion(Point seed);
int VisitedTiles();

/** @brief Next tile worth walking to, false when the floor has none left. */
bool FindExplorationTarget(const Player &player, Point from, Point &target);

/** @brief Step along the wall of an obstacle instead of standing still. */
bool WallFollowStep(Player &player);

/** @brief Last direction the hero actually moved in. */
extern Direction lastMovedDir;
/** @brief How long one wall-following run lasts, in ticks. */
constexpr int WallFollowRunTicks = 900;
/** @brief Directions one wall-following run has already tried. */
constexpr int WallFollowSteps = 400;
extern Direction wallHeading;
extern int wallFollowUntil;
extern int wallTrailCount;
extern std::array<uint8_t, MAXDUNX * MAXDUNY> wallTrail;

/** @brief Frontier the crawl is walking to right now. */
extern Point exploreGoal;
/** @brief How many goals have been tried from here. */
extern int exploreGoalTries;
/** @brief Tick the current goal was taken at. */
extern int exploreGoalSince;
/** @brief Goals one tile may offer before the crawl moves on. */
constexpr int ExploreGoalTriesLimit = 3;
/** @brief How long one frontier may hold the crawl before another is picked. */
constexpr int ExploreGoalTicks = 600;   // ticks one frontier may hold the crawl
/** @brief Direction of the current wander step. */
extern Direction wanderDir;

/** @brief Pick the next exploration step: one frontier at a time, held until reached. */
bool WanderStep(Player &player);

/** @brief Remember which tiles the hero can see from here. */
void MarkSeenTiles();

/** @brief Start a wall-following run from the hero tile. */
void BeginWallFollow();

} // namespace devilution::bot
